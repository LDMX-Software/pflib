#include "pflib/bittware/align_econt_apx.h"

#include <unistd.h>

#include <map>
#include <sstream>
#include <vector>

#include "pflib/Exception.h"
#include "pflib/Target.h"
#include "pflib/align_econ_rocs.h"

namespace pflib::bittware {

static auto the_log_{pflib::logging::get("align_econt_apx")};

// eTx per ECON-T
static constexpr int HCAL_N_ETX = 3;
static constexpr int ECAL_N_ETX = 6;
// measured on the HcalBackplane, the same for all links and power-ups
static constexpr int HCAL_WORD_POSITION = 4;

/// true if the lane is aligned and clean
static bool check_lane(APxTrig& apx, int lane, uint8_t ignored) {
  auto s = apx.lane_status(lane);
  std::stringstream bc0;
  int first_bc0 = -1;
  bool bc0_equal = true;
  for (int j{0}; j < APxTrig::ELINKS_PER_LANE; j++) {
    bc0 << " " << s.bc0_tick_count[j];
    if (ignored & (1 << j)) continue;
    if (first_bc0 < 0) first_bc0 = s.bc0_tick_count[j];
    if (s.bc0_tick_count[j] != first_bc0) bc0_equal = false;
  }
  pflib_log(info) << "lane " << lane << ": ready " << s.decoder_ready
                  << " aligned " << s.aligned << " frames " << s.frame_rate
                  << " fecErr " << s.fec_err_rate << " alignedData "
                  << s.aligned_data_rate << " bc0" << bc0.str();
  return s.decoder_ready and s.aligned and s.fec_err_rate == 0 and bc0_equal and
         first_bc0 > 0;
}

/// mask of ignored eLinks, the same for all HCal lanes
static uint8_t ignored_elinks(APxTrig& apx) {
  int delay;
  uint16_t pattern;
  uint8_t ignored;
  bool bypass;
  apx.get_alignment_setup(delay, pattern, ignored, bypass);
  return ignored;
}

/// arm the APx aligners, link reset the ECON-Ts, wait for alignment
static bool try_align(Target* tgt, APxTrig& apx, bool reset_decoders) {
  if (reset_decoders) {
    apx.reset_alignment();
  } else {
    apx.arm_aligners();
    usleep(500000);
  }
  tgt->fc().linkreset_econs();
  uint8_t ignored = ignored_elinks(apx);
  // aligned within a few ms, rates update every second
  usleep(1500000);
  bool ok = true;
  for (int lane{0}; lane < apx.n_lanes(); lane++) {
    ok = check_lane(apx, lane, ignored) and ok;
  }
  return ok;
}

void set_econt_word_position(Target* tgt, int iecon, bool is_hcal,
                             int position) {
  if (position < 0) {
    position = is_hcal ? HCAL_WORD_POSITION : ECAL_WORD_POSITION;
  }
  int n_etx = is_hcal ? HCAL_N_ETX : ECAL_N_ETX;
  for (int etx{0}; etx < n_etx; etx++) {
    tgt->econ(iecon).applyParameter(
        "FORMATTERBUFFER", "GLOBAL_ALIGN_SERIALIZER_" + std::to_string(etx),
        position);
  }
}

bool align_econt_apx(Target* tgt, APxTrig& apx, bool reset_decoders) {
  if (try_align(tgt, apx, reset_decoders)) return true;
  pflib_log(warn) << "TRIG lane not aligned, retry with ResetDecoders";
  return try_align(tgt, apx, true);
}

int apx_ecal_lane(int ilink) {
  static const std::map<int, int> lanes = {{3, 0}, {0, 1}, {1, 2}};
  auto it = lanes.find(ilink);
  return it == lanes.end() ? -1 : it->second;
}

void setup_ecal_econt(Target* tgt, int iecon, uint32_t link_reset_pattern) {
  std::map<std::string, std::map<std::string, uint64_t>> parameters;
  for (int erx{0}; erx < 12; erx++) {
    parameters["ERX"][std::to_string(erx) + "_ENABLE"] = 0;
  }
  const auto& mapping = tgt->getHardwareRocErxMappingTRG();
  for (int i_roc : tgt->roc_ids()) {
    for (int erx : mapping.at(i_roc).second) {
      parameters["ERX"][std::to_string(erx) + "_ENABLE"] = 1;
    }
  }
  // Best Choice on the sums of 9 channels
  parameters["CONFIGALGO"]["GLOBAL_ALG_TYPE"] = 2;
  parameters["CONFIGALGO"]["GLOBAL_ALG_HIGH_DENSITY"] = 1;
  parameters["ALGODROPLSB"]["GLOBAL_DROP_LSB"] = 0;
  auto& fmt = parameters["FORMATTERBUFFER"];
  fmt["GLOBAL_USE_SUM"] = 1;
  fmt["GLOBAL_ACTIVE_ETXS"] = (1 << ECAL_N_ETX) - 1;
  fmt["GLOBAL_LINK_RESET_PATTERN"] = link_reset_pattern;
  for (int etx{0}; etx < ECAL_N_ETX; etx++) {
    parameters["ETX"][std::to_string(etx) + "_INVERT_DATA"] = 0;
  }
  tgt->econ(iecon).applyParameters(parameters);
}

void align_ecal_econt_rocs(Target* tgt, int iecon) {
  std::map<std::string, std::map<std::string, uint64_t>> parameters;
  for (std::string half : {"0", "1"}) {
    parameters["DIGITALHALF_" + half]["ADC_TH"] = 0;
  }
  for (int ch{0}; ch < 72; ch++) {
    parameters["CH_" + std::to_string(ch)]["ADC_PEDESTAL"] = 0;
  }
  auto busy = tgt->tempApplyAllROCs(parameters);
  align_econ_rocs(tgt, iecon, false);
}

static bool try_align_ecal(Target* tgt, APxTrig& apx, int ecal_lane) {
  // arming again without the reset can freeze a lane
  apx.reset_ecal_alignment(ecal_lane);
  tgt->fc().linkreset_econs();
  usleep(1500000);
  if (not check_lane(apx, apx.n_lanes() + ecal_lane, 0)) return false;
  apx.reset_coinc_counts();
  usleep(500000);
  auto s = apx.ecal_lane_status(ecal_lane);
  pflib_log(info) << "ECal lane " << ecal_lane << ": BX headers in sequence "
                  << s.good << " errors " << s.header_errors << " of "
                  << s.words << " words, BX offset " << s.bx_offset
                  << " locked " << s.bx_locked << " late " << s.bx_late;
  return s.good and s.words > 0 and s.header_errors == 0;
}

/// eTx of an ECal lane without a BC0, their word did not match
static std::vector<int> unmatched_etx(APxTrig& apx, int ecal_lane) {
  auto s = apx.lane_status(apx.n_lanes() + ecal_lane);
  std::vector<int> etxs;
  for (int etx{0}; etx < ECAL_N_ETX; etx++) {
    if (s.bc0_tick_count[etx] == 0) etxs.push_back(etx);
  }
  return etxs;
}

bool align_ecal_econt_apx(Target* tgt, APxTrig& apx, int ecal_lane, int iecon,
                          int position) {
  if (ecal_lane < 0 or ecal_lane >= apx.n_ecal_lanes()) {
    PFEXCEPTION_RAISE("BadLane", "no ECal lane " + std::to_string(ecal_lane) +
                                     " in the APx firmware, it has " +
                                     std::to_string(apx.n_ecal_lanes()) +
                                     " ECal lanes");
  }
  if (position < 0) position = ECAL_WORD_POSITION;
  set_econt_word_position(tgt, iecon, false, position);
  if (try_align_ecal(tgt, apx, ecal_lane)) return true;
  // the lpGBT can sample an eTx one bit earlier or later
  for (int shift : {1, -1}) {
    auto etxs = unmatched_etx(apx, ecal_lane);
    // all unmatched: wrong position or no link
    if (etxs.empty() or etxs.size() == ECAL_N_ETX) break;
    for (int etx : etxs) {
      int shifted = (position + shift + 32) % 32;
      pflib_log(info) << "eTx " << etx << " not aligned, word position "
                      << shifted;
      tgt->econ(iecon).applyParameter(
          "FORMATTERBUFFER", "GLOBAL_ALIGN_SERIALIZER_" + std::to_string(etx),
          shifted);
    }
    if (try_align_ecal(tgt, apx, ecal_lane)) return true;
  }
  pflib_log(warn) << "ECal lane not aligned, retry";
  return try_align_ecal(tgt, apx, ecal_lane);
}

}  // namespace pflib::bittware
