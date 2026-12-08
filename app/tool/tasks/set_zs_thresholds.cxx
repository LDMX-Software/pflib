#include "set_zs_thresholds.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

#include "../daq_run.h"
#include "pflib/Compile.h"
#include "pflib/TRIG.h"
#include "pflib/utility/median.h"

ENABLE_LOGGING();

using Settings = std::map<std::string, std::map<std::string, uint64_t>>;
using Packet = pflib::packing::MultiSampleECONDEventPacket;
// pedestal per (ROC, channel)
using Peds = std::map<int, std::vector<double>>;
// masked (eRx, slot)
using Masks = std::set<std::pair<int, int>>;

// lpGBT I2C moves at most 16 bytes per transaction, 2 of them the address
static constexpr std::size_t MAX_CHUNK = 14;
// readouts this far from the channel median stay out of the pedestal
static constexpr int CLIP_ADC = 20;
// above this many kept channels per event a RUN pedestal is retaken once
static constexpr double MAX_KEPT_PER_EVENT = 5;
// ECON-D power-on ZS values per channel
static constexpr int DEFAULT_C = 255, DEFAULT_LAMBDA = 32, DEFAULT_KAPPA = 32;

// call f(start, n) for runs of contiguous addresses, at most MAX_CHUNK long
template <typename F>
static void for_each_chunk(const std::map<int, uint8_t>& regs, F f) {
  int start{-1}, n{0};
  for (const auto& [addr, val] : regs) {
    if (start >= 0 and addr == start + n and n < MAX_CHUNK) {
      n++;
      continue;
    }
    if (start >= 0) f(start, n);
    start = addr;
    n = 1;
  }
  if (start >= 0) f(start, n);
}

// read-modify-write like ECON::applyParameters, but with the ZS-aware map
// and in transfers the lpGBT I2C master can do
static void apply_with_zs(pflib::ECON& econ, const Settings& settings) {
  auto compiler = pflib::Compiler::get("econd::with_zs");
  auto touched = compiler.compile(settings);
  std::map<int, std::map<int, uint8_t>> chip_reg;
  for_each_chunk(touched[0], [&](int start, int n) {
    auto vals = econ.getValues(start, n);
    for (int i{0}; i < n; i++) chip_reg[0][start + i] = vals.at(i);
  });
  for (const auto& [page, vals] : settings) {
    for (const auto& [name, val] : vals) {
      compiler.compile(pflib::upper_cp(page), pflib::upper_cp(name), val,
                       chip_reg);
    }
  }
  for_each_chunk(chip_reg[0], [&](int start, int n) {
    std::vector<uint8_t> vals;
    for (int i{0}; i < n; i++) vals.push_back(chip_reg[0][start + i]);
    econ.setValues(start, vals);
  });
}

static void write_yaml(const Settings& settings, const std::string& out) {
  YAML::Node node;
  for (const auto& [page, vals] : settings) {
    for (const auto& [name, val] : vals) node[page][name] = val;
  }
  std::ofstream f{out};
  f << node << "\n";
}

// eRx of the active ROCs, half 0 first
static std::vector<std::pair<int, int>> active_erx(Target* tgt) {
  const auto& roc_half_to_erx = tgt->getHardwareRocErxMappingDAQ();
  std::vector<std::pair<int, int>> erx;
  for (int i_roc : tgt->roc_ids()) erx.push_back(roc_half_to_erx.at(i_roc));
  return erx;
}

/**
 * Internal-L1A, 1-sample DAQ for the task runs (like DAQ.SETUP.CONFIG with
 * 1 sample, SOI 0 and ENABLE without central L1A or AXIS); the previous
 * DAQ and fast control setup comes back when it goes out of scope.
 */
class TaskDAQ {
  Target* tgt_;
  int econid_, samples_, soi_, trig_l1a_{-1};
  bool enabled_, axis_, l1aen_, extl1a_;

  void set_samples(int samples, int soi, int trig_l1a) {
    tgt_->daq().setup(econid_, samples, soi);
    if (tgt_->trig()) tgt_->trig()->set_l1a_per_ror(trig_l1a);
    tgt_->fc().setL1AperROR(samples);
  }

 public:
  explicit TaskDAQ(Target* tgt) : tgt_{tgt} {
    auto& daq{tgt->daq()};
    econid_ = daq.econid();
    samples_ = daq.samples_per_ror();
    soi_ = daq.soi();
    enabled_ = daq.enabled();
    axis_ = daq.AXIS_enabled();
    tgt->fc().fc_enables_read(l1aen_, extl1a_);
    if (tgt->trig()) trig_l1a_ = tgt->trig()->get_l1a_per_ror();
    tgt->fc().fc_enables(false, false);
    daq.enable(false);
    set_samples(1, 0, 1);
    daq.AXIS_enable(false);
    daq.enable(true);
    tgt->fc().fc_enables(true, false);
  }
  ~TaskDAQ() {
    try {
      auto& daq{tgt_->daq()};
      tgt_->fc().fc_enables(false, false);
      daq.enable(false);
      set_samples(samples_, soi_, trig_l1a_ < 0 ? samples_ : trig_l1a_);
      daq.AXIS_enable(axis_);
      daq.enable(enabled_);
      tgt_->fc().fc_enables(l1aen_, extl1a_);
    } catch (const pflib::Exception& e) {
      pflib_log(error) << "DAQ setup not restored: " << e.message();
    }
  }
};

// 1-sample pedestal-trigger run
static std::vector<Packet> task_run(Target* tgt, int nevents) {
  TaskDAQ guard{tgt};
  tgt->setup_run(1, Target::DaqFormat::ECOND_SW_HEADERS, 1);
  DecodeAndBuffer buffer{static_cast<std::size_t>(nevents), tgt->nrocs() * 2};
  daq_run(tgt, "PEDESTAL", buffer, nevents, pftool::state.daq_rate);
  return buffer.get_buffer();
}

// SOI present, no ECON-D header/CRC errors, Stat good on the given links
static bool clean(const Packet& ep, const std::set<int>& links) {
  if (ep.i_soi >= ep.samples.size()) return false;
  const auto& s{ep.soi()};
  for (bool c : s.corruption) {
    if (c) return false;
  }
  for (int l : links) {
    if (s.links.at(l).corruption[0]) return false;
  }
  return true;
}

// pass-through pedestal run: per channel mean of the clean events after
// dropping readouts more than CLIP_ADC from the median
static Peds run_pedestals(Target* tgt, pflib::ECON& econ, int nevents) {
  econ.applyParameter("ROCDAQCTRL", "GLOBAL_PASS_THRU_MODE", 1);
  auto data = task_run(tgt, nevents);
  const auto& mapping = tgt->getRocErxMapping();
  std::set<int> links;
  for (int i_roc : tgt->roc_ids()) {
    links.insert(mapping.toErxChannel(i_roc, 0).first);
    links.insert(mapping.toErxChannel(i_roc, 36).first);
  }
  std::vector<const Packet*> use;
  for (const auto& ep : data) {
    if (clean(ep, links)) use.push_back(&ep);
  }
  pflib_log(info) << "pedestal run: " << use.size() << " of " << data.size()
                  << " events clean";
  if (use.size() * 2 < data.size()) {
    // persistent link errors: better all events than none
    pflib_log(warn) << "fewer than half the events clean, using all";
    use.clear();
    for (const auto& ep : data) {
      if (ep.i_soi < ep.samples.size()) use.push_back(&ep);
    }
  }
  if (use.empty()) {
    PFEXCEPTION_RAISE("NoData", "no events in the pedestal run");
  }

  Peds ped;
  for (int i_roc : tgt->roc_ids()) {
    ped[i_roc].resize(72);
    for (int ch{0}; ch < 72; ch++) {
      auto [i_erx, i_ch] = mapping.toErxChannel(i_roc, ch);
      std::vector<int> adcs;
      for (const auto* ep : use)
        adcs.push_back(ep->soi().channel(i_erx, i_ch).adc());
      int med = pflib::utility::median(adcs);
      double sum{0};
      int n{0};
      for (int a : adcs) {
        if (std::abs(a - med) > CLIP_ADC) continue;
        sum += a;
        n++;
      }
      ped[i_roc][ch] = n > 0 ? sum / n : med;
    }
  }
  return ped;
}

static Peds calib_pedestals(Target* tgt, const std::string& fname) {
  YAML::Node expected;
  try {
    expected = YAML::LoadFile(fname)["expected_pedestal"];
  } catch (const YAML::Exception& e) {
    PFEXCEPTION_RAISE("BadFile", "Unable to load calibration " + fname);
  }
  if (not expected) {
    PFEXCEPTION_RAISE("BadConf", fname + " has no expected_pedestal");
  }
  Peds ped;
  for (int i_roc : tgt->roc_ids()) {
    auto exp = expected["roc" + std::to_string(i_roc)];
    if (not exp or exp.size() != 72) {
      pflib_log(warn) << "no expected pedestal for ROC " << i_roc;
      continue;
    }
    for (int ch{0}; ch < 72; ch++) ped[i_roc].push_back(exp[ch].as<double>());
  }
  return ped;
}

// T as one value or per ROC "roc:T,..."; every active ROC needs one
static std::map<int, int> parse_margin(const std::string& spec,
                                       const std::vector<int>& rocs) {
  std::map<int, int> margin;
  try {
    if (spec.find(':') == std::string::npos) {
      for (int i_roc : rocs) margin[i_roc] = std::stoi(spec);
      return margin;
    }
    std::stringstream ss{spec};
    std::string item;
    while (std::getline(ss, item, ',')) {
      auto colon = item.find(':');
      if (colon == std::string::npos) throw std::invalid_argument(item);
      margin[std::stoi(item.substr(0, colon))] =
          std::stoi(item.substr(colon + 1));
    }
  } catch (const std::logic_error& e) {
    PFEXCEPTION_RAISE("BadConf", "cannot parse T '" + spec + "'");
  }
  for (int i_roc : rocs) {
    if (margin.count(i_roc) == 0) {
      PFEXCEPTION_RAISE("BadConf", "no T for ROC " + std::to_string(i_roc) +
                                       " in '" + spec + "'");
    }
  }
  return margin;
}

// <eRx>_ZS_MASK_I_<slot> entries != 0 under ZS, other entries ignored
static Masks load_masks(const std::string& fname) {
  YAML::Node node;
  try {
    node = YAML::LoadFile(fname);
  } catch (const YAML::Exception& e) {
    PFEXCEPTION_RAISE("BadFile", "Unable to load mask file " + fname);
  }
  static const std::regex key{"^([0-9]+)_ZS_MASK_I_([0-9]+)$"};
  Masks masks;
  for (const auto& page : node) {
    if (pflib::upper_cp(page.first.as<std::string>()) != "ZS") continue;
    for (const auto& param : page.second) {
      std::smatch m;
      auto name = pflib::upper_cp(param.first.as<std::string>());
      if (not std::regex_match(name, m, key)) continue;
      if (param.second.as<int>() == 0) continue;
      masks.emplace(std::stoi(m[1].str()), std::stoi(m[2].str()));
    }
  }
  pflib_log(info) << masks.size() << " masked channels in " << fname;
  return masks;
}

// c = round(ped) + T, masked channels and the calib slot (18) at c = 255
static Settings zs_settings(Target* tgt, const Peds& ped,
                            const std::map<int, int>& margin, int lambda,
                            int kappa, const Masks& masks, bool zs_on) {
  // ZS page names use the physical eRx
  const auto& roc_half_to_erx = tgt->getHardwareRocErxMappingDAQ();
  Settings settings;
  auto& zs = settings["ZS"];
  std::set<int> used_erx;
  for (const auto& [i_roc, peds] : ped) {
    int c_min{255}, c_max{0}, n_masked{0}, n_clipped{0};
    for (int half{0}; half < 2; half++) {
      int erx = half == 0 ? roc_half_to_erx.at(i_roc).first
                          : roc_half_to_erx.at(i_roc).second;
      used_erx.insert(erx);
      std::string pre = std::to_string(erx) + "_ZS_";
      for (int slot{0}; slot < 37; slot++) {
        bool mask = masks.count({erx, slot}) > 0;
        int c{255};
        if (slot != 18 and not mask) {
          int ch = 36 * half + (slot < 18 ? slot : slot - 1);
          int c_want = std::lround(peds[ch]) + margin.at(i_roc);
          n_clipped += c_want > 255;
          c = std::clamp(c_want, 0, 255);
          c_min = std::min(c_min, c);
          c_max = std::max(c_max, c);
        }
        if (mask and slot != 18) n_masked++;
        std::string s = std::to_string(slot);
        zs[pre + "C_I_" + s] = c;
        zs[pre + "LAMBDA_" + s] = lambda;
        zs[pre + "KAPPA_" + s] = kappa;
        zs[pre + "MASK_I_" + s] = mask ? 1 : 0;
      }
    }
    pflib_log(info) << "ROC " << i_roc << ": T " << margin.at(i_roc)
                    << ", c from " << c_min << " to " << c_max << ", "
                    << n_masked << " masked";
    if (n_clipped > 0) {
      pflib_log(warn) << "ROC " << i_roc << ": pedestal + T above 255 in "
                      << n_clipped
                      << " channels, c clipped: lower the pedestals";
    }
  }
  int n_other{0};
  for (const auto& [erx, slot] : masks) n_other += used_erx.count(erx) == 0;
  if (n_other > 0) {
    pflib_log(info) << n_other << " masks on eRx of inactive ROCs ignored";
  }
  settings["ROCDAQCTRL"]["GLOBAL_PASS_THRU_MODE"] = zs_on ? 0 : 1;
  return settings;
}

// short ZS run: kept channels per event for each ROC, returns the sum
static double check_kept(Target* tgt, int nevents) {
  auto data = task_run(tgt, nevents);
  const auto& mapping = tgt->getRocErxMapping();
  std::size_t n_ev{0};
  for (const auto& ep : data) n_ev += ep.i_soi < ep.samples.size();
  if (n_ev == 0) {
    pflib_log(warn) << "no events in the check run";
    return 0;
  }
  double total{0};
  for (int i_roc : tgt->roc_ids()) {
    long kept{0};
    for (const auto& ep : data) {
      if (ep.i_soi >= ep.samples.size()) continue;
      for (int ch{0}; ch < 72; ch++) {
        auto [i_erx, i_ch] = mapping.toErxChannel(i_roc, ch);
        kept += ep.soi().channel(i_erx, i_ch).adc() > 0;
      }
    }
    double per_event = double(kept) / n_ev;
    total += per_event;
    pflib_log(info) << "ROC " << i_roc << ": " << per_event
                    << " kept channels/event (" << 100 * per_event / 72 << "%)";
  }
  pflib_log(info) << total << " kept channels/event over " << n_ev << " events";
  return total;
}

void set_zs_thresholds(Target* tgt) {
  auto& econ = tgt->econ(pftool::state.iecon);
  if (econ.type() != "econd") {
    PFEXCEPTION_RAISE("BadEcon", "ECON " + std::to_string(pftool::state.iecon) +
                                     " is not an ECON-D");
  }
  auto source = pftool::readline(
      "Pedestal source (RUN, CALIB), YAML, or PT (back to pass-through): ",
      {"RUN", "CALIB", "YAML", "PT"}, "RUN");

  if (source == "PT") {
    bool reset = pftool::readline_bool(
        "Also reset thresholds and masks to power-on values? ", false);
    Settings settings;
    settings["ROCDAQCTRL"]["GLOBAL_PASS_THRU_MODE"] = 1;
    if (reset) {
      for (auto [e0, e1] : active_erx(tgt)) {
        for (int erx : {e0, e1}) {
          std::string pre = std::to_string(erx) + "_ZS_";
          for (int slot{0}; slot < 37; slot++) {
            std::string s = std::to_string(slot);
            settings["ZS"][pre + "C_I_" + s] = DEFAULT_C;
            settings["ZS"][pre + "LAMBDA_" + s] = DEFAULT_LAMBDA;
            settings["ZS"][pre + "KAPPA_" + s] = DEFAULT_KAPPA;
            settings["ZS"][pre + "MASK_I_" + s] = 0;
          }
        }
      }
    }
    apply_with_zs(econ, settings);
    pflib_log(info) << "ECON " << pftool::state.iecon << " back to pass-through"
                    << (reset ? ", ZS registers at power-on values" : "");
    return;
  }

  if (source == "YAML") {
    auto fname = pftool::readline("ZS settings file: ");
    YAML::Node node;
    try {
      node = YAML::LoadFile(fname);
    } catch (const YAML::Exception& e) {
      PFEXCEPTION_RAISE("BadFile", "Unable to load " + fname);
    }
    Settings settings;
    for (const auto& page : node) {
      for (const auto& param : page.second) {
        settings[page.first.as<std::string>()][param.first.as<std::string>()] =
            param.second.as<uint64_t>();
      }
    }
    apply_with_zs(econ, settings);
    pflib_log(info) << "applied " << fname << " to ECON "
                    << pftool::state.iecon;
    return;
  }

  int nevents{0};
  std::string calib;
  if (source == "RUN") {
    nevents = pftool::readline_int("Number of pedestal events: ", 1000);
  } else {
    calib = pftool::readline("Calibration file: ", pftool::state.calib_file);
  }
  // ESA26 margins: ECal 5, HCal 10
  auto margin = parse_margin(
      pftool::readline(
          "Threshold above pedestal T (ADC), one value or per ROC roc:T,... : ",
          pftool::state.readout_config_is_hcal() ? "10" : "5"),
      tgt->roc_ids());
  int lambda = pftool::readline_int("ZS lambda (CM weight / 32): ", 0);
  int kappa = pftool::readline_int("ZS kappa (BX-1 weight / 32): ", 0);
  auto mask_file = pftool::readline("Channel mask file (blank for none): ", "");
  bool zs_on =
      pftool::readline_bool("Turn ZS on (pass-through off) after? ", true);
  int n_check =
      zs_on ? pftool::readline_int(
                  "Events in the kept-channel check (0 to skip): ", 1000)
            : 0;
  auto out = pftool::readline_path("econd-zs", ".yaml");

  Masks masks;
  if (not mask_file.empty()) masks = load_masks(mask_file);

  for (int attempt{0};; attempt++) {
    auto ped = source == "RUN" ? run_pedestals(tgt, econ, nevents)
                               : calib_pedestals(tgt, calib);
    auto settings = zs_settings(tgt, ped, margin, lambda, kappa, masks, zs_on);
    apply_with_zs(econ, settings);
    write_yaml(settings, out);
    pflib_log(info) << "ZS thresholds written to ECON " << pftool::state.iecon
                    << " and " << out << ", pass-through " << (zs_on ? 0 : 1);
    if (n_check <= 0) break;
    double kept = check_kept(tgt, n_check);
    if (kept <= MAX_KEPT_PER_EVENT) break;
    // a corrupt pass-through capture gives useless thresholds
    if (source != "RUN" or attempt > 0) {
      pflib_log(warn) << "more than " << MAX_KEPT_PER_EVENT
                      << " kept channels/event: check pedestals and masks";
      break;
    }
    pflib_log(warn) << "more than " << MAX_KEPT_PER_EVENT
                    << " kept channels/event: taking pedestals again";
  }
}
