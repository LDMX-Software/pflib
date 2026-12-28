#include "ecal_apx_trig.h"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>
#include <sstream>

#include "../set_zs_thresholds.h"
#include "pflib/align_econ_lpgbt.h"
#include "pflib/align_econ_rocs.h"

#ifdef USE_ROGUE
#include "pflib/bittware/APxTrig.h"
#include "pflib/bittware/align_econt_apx.h"
#endif

ENABLE_LOGGING();

#ifdef USE_ROGUE

using pflib::bittware::APxTrig;

// the ECON-T of an ECal module, the ECON-D is 0
static constexpr int ECON_T = 1;
static constexpr int N_TC = 48;
static constexpr int TC_PER_ERX = 4;
// power-on calibration factor of a trigger cell, 0 switches it off
static constexpr int DEFAULT_CAL = 2048;
// an empty high-density trigger cell is decoded as 4
static constexpr int EMPTY_TC = 4;
// a pedestal of 255 switches a channel off in the trigger
static constexpr int CHANNEL_OFF = 255;

/**
 * link resets only to one optical link while it exists; the masks survive
 * power cycles of the layers, so they always go back to 0
 */
class LinkResetMask {
  pflib::FastControl& fc_;

 public:
  LinkResetMask(pflib::FastControl& fc, int ilink) : fc_{fc} {
    int lr, l1a, calib, resets;
    if (not fc_.fc_get_masks(lr, l1a, calib, resets)) {
      PFEXCEPTION_RAISE("NoMasks",
                        "The Bittware firmware has no fast control masks, the "
                        "link resets would disturb the other layers.");
    }
    fc_.fc_set_masks(0xf & ~(1 << ilink), 0, 0, 0);
  }
  ~LinkResetMask() {
    try {
      fc_.fc_set_masks(0, 0, 0, 0);
    } catch (const std::exception& e) {
      pflib_log(error) << "fast control masks not cleared: " << e.what();
    }
  }
};

// "32-35,40" to a set of trigger cells
static std::set<int> parse_cells(const std::string& spec) {
  std::set<int> cells;
  std::stringstream ss{spec};
  std::string item;
  try {
    while (std::getline(ss, item, ',')) {
      auto dash = item.find('-');
      int first = std::stoi(item.substr(0, dash));
      int last =
          dash == std::string::npos ? first : std::stoi(item.substr(dash + 1));
      if (first < 0 or last >= N_TC or first > last) {
        throw std::out_of_range(item);
      }
      for (int tc{first}; tc <= last; tc++) cells.insert(tc);
    }
  } catch (const std::logic_error& e) {
    PFEXCEPTION_RAISE("BadConf",
                      "cannot parse the trigger cells '" + spec + "'");
  }
  return cells;
}

// module sum as sent by the ECON-T, 5E+3M
static int encode_sum(uint32_t sum) {
  if (sum < 8) return sum;
  int msb = 31 - __builtin_clz(sum);
  return ((msb - 2) << 3) | ((sum >> (msb - 3)) & 0x7);
}

static void run_mode(Target* tgt) {
  auto& econ = tgt->econ(ECON_T);
  econ.setRunMode(true, 1, 0);
  for (int i_roc : tgt->roc_ids()) tgt->roc(i_roc).setRunMode(true);
  for (int i{0}; i < 10 and not econ.isRunMode(); i++) sleep(1);
  if (not econ.isRunMode()) {
    econ.print_status();
    PFEXCEPTION_RAISE("NotReady", "ECON-T does not get into RUNMODE.");
  }
}

static void load_pedestals(Target* tgt, const Peds& peds, const Masks& masks) {
  const auto& roc_half_to_erx = tgt->getHardwareRocErxMappingDAQ();
  for (const auto& [i_roc, ped] : peds) {
    std::map<std::string, std::map<std::string, uint64_t>> parameters;
    int n_masked{0}, n_clipped{0};
    for (int ch{0}; ch < 72; ch++) {
      const auto& erx = roc_half_to_erx.at(i_roc);
      int slot = ch % 36;
      if (slot >= 18) slot++;  // calib slot
      int val = std::lround(ped.at(ch));
      if (masks.count({ch < 36 ? erx.first : erx.second, slot}) > 0) {
        val = CHANNEL_OFF;
        n_masked++;
      } else if (val >= CHANNEL_OFF) {
        n_clipped++;
      }
      parameters["CH_" + std::to_string(ch)]["ADC_PEDESTAL"] =
          std::clamp(val, 0, CHANNEL_OFF);
    }
    tgt->roc(i_roc).applyParameters(parameters);
    pflib_log(info) << "ROC " << i_roc << ": trigger pedestals loaded, "
                    << n_masked << " masked, " << n_clipped << " clipped";
  }
}

void ecal_apx_trig(Target* tgt) {
  auto apx = dynamic_cast<APxTrig*>(tgt->trig());
  int ilink = pftool::state.target_ilink;
  if (not apx or ilink < 0) {
    PFEXCEPTION_RAISE("BadTarget",
                      "ECAL_APX_TRIG needs an EcalSMMBittware target with "
                      "trig_host set to the APx.");
  }

  int lane = pftool::readline_int("ECal lane of this layer on the APx: ",
                                  pflib::bittware::apx_ecal_lane(ilink));
  bool align = pftool::readline_bool(
      "Configure the ECON-T and align its inputs and bits? ", true);
  auto source = pftool::readline(
      "Trigger pedestals from (RUN, CALIB) or keep them (KEEP): ",
      {"RUN", "CALIB", "KEEP"}, "RUN");
  int nevents{0};
  std::string calib, mask_file;
  if (source == "RUN") {
    nevents = pftool::readline_int("Number of pedestal events: ", 1000);
  } else if (source == "CALIB") {
    calib = pftool::readline("Calibration file: ", pftool::state.calib_file);
  }
  if (source != "KEEP") {
    mask_file =
        pftool::readline("Channel mask file, as for ZS (blank for none): ", "");
  }
  int adc_th = pftool::readline_int("ADC threshold above pedestal: ", 8);
  auto off_cells = parse_cells(pftool::readline(
      "Trigger cells to switch off, e.g. 32-35,40 (blank for none): ", ""));
  int position =
      pftool::readline_int("Word position of the ECON-T (-1 scans it): ",
                           pflib::bittware::ECAL_WORD_POSITION);
  int threshold = pftool::readline_int(
      "Layer threshold on the APx (-1 is one step above empty): ", -1);
  int lane_mask = pftool::readline_int(
      "Layers used by the APx, mask of ECal lanes: ", lane < 0 ? 0 : 1 << lane,
      true);
  int seconds = pftool::readline_int("Seconds for the rates: ", 5);

  pflib_log(info) << "APx " << apx->mem().host() << " firmware 0x" << std::hex
                  << apx->fw_version() << std::dec << ", "
                  << apx->n_ecal_lanes() << " ECal lanes";
  if (lane < 0 or lane >= apx->n_ecal_lanes()) {
    PFEXCEPTION_RAISE(
        "BadLane", "The APx firmware has no ECal lane " + std::to_string(lane) +
                       ", it has " + std::to_string(apx->n_ecal_lanes()) +
                       " (0: firmware without the ECal trigger inputs).");
  }

  int wait;
  uint16_t pattern;
  uint8_t ignored;
  bool bypass;
  apx->get_alignment_setup(wait, pattern, ignored, bypass);

  auto& econ = tgt->econ(ECON_T);
  if (align) {
    pflib::bittware::setup_ecal_econt(tgt, ECON_T, pattern);
    run_mode(tgt);
    pflib::align_econ_lpgbt_bit(tgt, ECON_T, false, false);
    LinkResetMask only_this_layer{tgt->fc(), ilink};
    pflib::align_econ_rocs(tgt, ECON_T, false);
  }

  if (source != "KEEP") {
    Masks masks;
    if (not mask_file.empty()) masks = load_masks(mask_file);
    load_pedestals(tgt,
                   source == "RUN" ? run_pedestals(tgt, tgt->econ(0), nevents)
                                   : calib_pedestals(tgt, calib),
                   masks);
  }
  std::map<std::string, std::map<std::string, uint64_t>> trig;
  for (std::string half : {"DIGITALHALF_0", "DIGITALHALF_1"}) {
    trig[half]["SELTC4"] = 0;
    trig[half]["ADC_TH"] = adc_th;
  }
  for (int i_roc : tgt->roc_ids()) tgt->roc(i_roc).applyParameters(trig);

  // cells of the ROCs that are not active would add their empty value
  std::set<int> on_cells;
  const auto& mapping = tgt->getHardwareRocErxMappingTRG();
  for (int i_roc : tgt->roc_ids()) {
    for (int erx : mapping.at(i_roc).second) {
      for (int k{0}; k < TC_PER_ERX; k++) on_cells.insert(TC_PER_ERX * erx + k);
    }
  }
  for (int tc : off_cells) on_cells.erase(tc);
  // one by one, a block write of this page does not reach the chip
  for (int tc{0}; tc < N_TC; tc++) {
    econ.applyParameter("CAL", std::to_string(tc),
                        on_cells.count(tc) > 0 ? DEFAULT_CAL : 0);
  }
  int empty = encode_sum(EMPTY_TC * on_cells.size());
  pflib_log(info) << on_cells.size() << " trigger cells on, empty module sum "
                  << empty;

  bool aligned{false};
  for (int pos = std::max(position, 0);
       pos < (position < 0 ? 32 : position + 1) and not aligned; pos++) {
    pflib::bittware::set_econt_word_position(tgt, ECON_T, false, pos);
    aligned = pflib::bittware::align_ecal_econt_apx(tgt, *apx, lane);
    if (aligned) pflib_log(info) << "aligned at word position " << pos;
  }
  if (not aligned) {
    PFEXCEPTION_RAISE("NotAligned",
                      "ECal lane not aligned: check the fiber, the APx "
                      "receiver (HcalTrig.py ecal) and the word position.");
  }

  if (threshold < 0) threshold = empty + 1;
  apx->set_register(
      "CaloLayerCoincidence.EcalThreshold[" + std::to_string(lane) + "]",
      threshold);
  apx->set_register("CaloLayerCoincidence.EcalLaneMask", lane_mask);

  if (seconds > 0) {
    apx->reset_coinc_counts();
    auto t0 = std::chrono::steady_clock::now();
    sleep(seconds);
    auto s = apx->ecal_lane_status(lane);
    double dt =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    pflib_log(info) << "ECal lane " << lane << ": words " << s.words / dt
                    << " Hz, header errors " << s.header_errors << ", hits "
                    << s.hits / dt << " Hz at threshold " << threshold;
    if (s.hits == s.words) {
      pflib_log(warn) << "every word is a hit: threshold below the empty sum";
    }
  }
}

#else

void ecal_apx_trig(Target* tgt) {
  PFEXCEPTION_RAISE("NoImpl", "ECAL_APX_TRIG requires Rogue.");
}

#endif
