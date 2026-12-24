#include "hcal_apx_trig.h"

#include <unistd.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <chrono>
#include <sstream>

#ifdef USE_ROGUE
#include "pflib/bittware/APxTrig.h"
#include "pflib/bittware/align_econt_apx.h"
#endif

ENABLE_LOGGING();

#ifdef USE_ROGUE

using pflib::bittware::APxTrig;

// HCal app FC clock in kHz when the FC receiver is locked
static const int FC_CLK_KHZ = 185720;
static const int FC_CLK_TOLERANCE_KHZ = 200;

static uint32_t parse_value(std::string s) {
  std::string l = s;
  std::transform(l.begin(), l.end(), l.begin(), ::tolower);
  if (l == "true") return 1;
  if (l == "false") return 0;
  return std::stoul(s, nullptr, 0);
}

/**
 * apply the scalar HcalDataRx and HighPeakTrigger settings of a run
 * control yaml, nested maps (FcManager) and unknown names are left
 * to the run control
 */
static int apply_yaml(APxTrig& apx, const std::string& fname) {
  YAML::Node cur = YAML::LoadFile(fname);
  for (const char* key :
       {"Esa26Root", "HcalTriggerSubsystem", "Esa26HcalAPx", "HcalAppCore"}) {
    if (cur[key]) cur.reset(cur[key]);
  }
  int n_set = 0;
  for (const std::string dev : {"HcalDataRx", "HighPeakTrigger"}) {
    if (not cur[dev]) continue;
    for (const auto& kv : cur[dev]) {
      auto name = kv.first.as<std::string>();
      if (name == "enable") continue;
      std::string full = dev + "." + name;
      if (not kv.second.IsScalar() or not apx.has_register(full)) {
        pflib_log(debug) << "skip " << full;
        continue;
      }
      apx.set_register(full, parse_value(kv.second.as<std::string>()));
      n_set++;
    }
  }
  return n_set;
}

void hcal_apx_trig(Target* tgt) {
  auto apx = dynamic_cast<APxTrig*>(tgt->trig());
  if (not apx) {
    PFEXCEPTION_RAISE("BadTarget",
                      "HCAL_APX_TRIG needs an HcalBackplaneBittware target "
                      "with trig_host set to the APx.");
  }

  std::string cfg = pftool::readline(
      "Run control trigger yaml for HcalDataRx/HighPeakTrigger "
      "('none' keeps the APx settings): ",
      "none");
  int pattern =
      pftool::readline_int("ECON-T link reset pattern: ", 0x526, true);
  int wait = pftool::readline_int("Align capture wait (BX): ", 41);
  bool reset_decoders = pftool::readline_bool(
      "ResetDecoders first (needed after a front-end power cycle)? ", true);
  int floor = pftool::readline_int(
      "LUT floor, encoded zero of the STC sum (-1 skips the LUT): ", 4);
  int seconds = pftool::readline_int("Seconds for the OR rate: ", 5);

  pflib_log(info) << "APx " << apx->mem().host() << " firmware 0x" << std::hex
                  << apx->fw_version() << std::dec;
  auto lane0 = apx->lane_status(0);
  if (std::abs(static_cast<int>(lane0.fc_clk_rate) - FC_CLK_KHZ) >
      FC_CLK_TOLERANCE_KHZ) {
    pflib_log(warn) << "HCal app fcClk " << lane0.fc_clk_rate << " kHz (expect "
                    << FC_CLK_KHZ << "): run a TDAQ Configure first";
  }

  if (cfg != "none" and not cfg.empty()) {
    int n = apply_yaml(*apx, cfg);
    pflib_log(info) << "applied " << n << " settings from " << cfg;
  }

  int delay;
  uint16_t old_pattern;
  uint8_t ignored;
  bool bypass;
  apx->get_alignment_setup(delay, old_pattern, ignored, bypass);
  if (bypass) {
    pflib_log(warn) << "AlignBypass was on, turning it off";
  }
  apx->setup_alignment(wait, pattern, ignored, false);

  if (not pflib::bittware::align_econt_apx(tgt, *apx, reset_decoders)) {
    PFEXCEPTION_RAISE("NotAligned",
                      "APx TRIG lane not aligned: check the ECON-T bring-up "
                      "and the APx GTY (HcalTrig.py gty).");
  }
  pflib_log(info) << "TRIG lane aligned";

  if (floor >= 0) {
    auto start = std::chrono::steady_clock::now();
    apx->load_lut(floor);
    int errors = apx->verify_lut(floor);
    double dt =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
            .count();
    pflib_log(info) << "LUT floor " << floor << " loaded and verified in " << dt
                    << " s, mismatches " << errors;
    if (errors > 0) {
      PFEXCEPTION_RAISE("LutMismatch", "APx LUT read back differs.");
    }
  }

  if (apx->get_register("HcalDataRx.UseRealData") == 0) {
    pflib_log(warn) << "UseRealData is off: the trigger sees fake data";
  }
  auto params = apx->get_algo_setup();
  std::stringstream thr;
  for (std::size_t i{1}; i < params.size(); i++) thr << " " << params[i];
  pflib_log(info) << "veto 0x" << std::hex << params[0] << std::dec
                  << " thresholds" << thr.str();

  if (seconds > 0) {
    uint32_t c0 = apx->trig_count();
    auto t0 = std::chrono::steady_clock::now();
    sleep(seconds);
    uint32_t c1 = apx->trig_count();
    double dt =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    pflib_log(info) << "OR rate " << (c1 - c0) / dt << " Hz (" << (c1 - c0)
                    << " in " << dt << " s)";
  }
}

#else

void hcal_apx_trig(Target* tgt) {
  PFEXCEPTION_RAISE("NoImpl", "HCAL_APX_TRIG requires Rogue.");
}

#endif
