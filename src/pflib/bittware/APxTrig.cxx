#include "pflib/bittware/APxTrig.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <regex>

#include "pflib/Exception.h"
#include "pflib/utility/string_format.h"

namespace pflib::bittware {

// Esa26HcalAPx: HcalAppCore at 0x8000_0000
static constexpr uint64_t APP = 0x80000000;
// HcalDataRx registers (HcalDataRx at APP + 0x2000_0000, regs at +0x1_0000)
static constexpr uint64_t RX = APP + 0x20000000 + 0x10000;
static constexpr uint64_t RAW_DAQ = APP + 0x100000;
static constexpr uint64_t TRIG_DAQ = APP + 0x101000;
static constexpr uint64_t HIGH_PEAK = APP + 0x102000;
static constexpr uint64_t DECODER = APP + 0x103000;
// CaloLayerCoincidence, only in firmware with ECal lanes
static constexpr uint64_t COINC = APP + 0x104000;

// HcalDataRx command bits at RX + 0x008
static constexpr uint32_t CMD_RESET_DECODERS = 0x1;
static constexpr uint32_t CMD_ARM_ALIGNERS = 0x2;
static constexpr uint32_t CMD_ECAL_RESET_DECODERS = 0x4;
static constexpr uint32_t CMD_ECAL_ARM_ALIGNERS = 0x8;

// lane registers, relative to lane_base
static constexpr uint32_t LANE_SPY_INDEX = 0x00;
static constexpr uint32_t LANE_STATUS = 0x04;
static constexpr uint32_t LANE_SPY_WORD = 0x08;
static constexpr uint32_t LANE_IGNORE = 0x0C;
static constexpr uint32_t LANE_RATES = 0x10;
static constexpr uint32_t LANE_WAITING = 0x30;
static constexpr uint32_t LANE_BC0 = 0x38;
static constexpr uint32_t LANE_BX_HOLD = 0x40;

// HcalEcontDecoder LUT registers
static constexpr uint32_t LUT_CONF = 0x00;
static constexpr uint32_t LUT_WRITE = 0x04;
static constexpr uint32_t LUT_READ = 0x08;
static constexpr uint32_t LUT_SIZE = 0x0C;
static constexpr uint32_t LUT_LANE = 0x10;
static constexpr int LUT_ENTRIES = 512;

// decoders need ~2 s to lock after ResetDecoders
static constexpr int DECODER_LOCK_TIMEOUT_MS = 5000;

static const std::map<std::string, std::pair<uint64_t, uint32_t>>&
named_registers() {
  static const std::map<std::string, std::pair<uint64_t, uint32_t>> regs = {
      {"HcalDataRx.UseRealData", {RX + 0x000, 0x1}},
      {"HcalDataRx.TimestampDelay", {RX + 0x004, 0xf}},
      {"HcalDataRx.AlignPattern", {RX + 0x010, 0x7ff}},
      {"HcalDataRx.AlignCaptureWait", {RX + 0x014, 0xfff}},
      {"HcalDataRx.AlignBypass", {RX + 0x018, 0x1}},
      {"HcalDataRx.RealDataEnabled", {RX + 0x01C, 0x1}},
      {"HcalDataRx.NumLanes", {RX + 0x01C, 0xff00}},
      {"HcalDataRx.ReadPhase", {RX + 0x020, 0x7}},
      {"HcalDataRx.Bc0ReadBx", {RX + 0x020, 0x1f8}},
      {"HcalDataRx.BxHoldTarget", {RX + 0x024, 0x7}},
      {"HcalDataRx.BxHoldEnable", {RX + 0x024, 0x100}},
      {"HcalRawTrigDaq.WindowDelay", {RAW_DAQ + 0x00, 0xff}},
      {"HcalRawTrigDaq.WindowSizeRaw", {RAW_DAQ + 0x10, 0x7f}},
      {"HcalRawTrigDaq.LanesAligned", {RAW_DAQ + 0x20, 0xf}},
      {"HighPeakTriggerDaq.DelayWr", {TRIG_DAQ + 0x00, 0xff}},
      {"HighPeakTriggerDaq.DelayRd", {TRIG_DAQ + 0x04, 0xff}},
      {"HighPeakTriggerDaq.Aligned", {TRIG_DAQ + 0x04, 0x100}},
      {"HighPeakTrigger.VetoMask", {HIGH_PEAK + 0x00, 0xff}},
      {"HighPeakTrigger.NumLanes", {HIGH_PEAK + 0x04, 0xff}},
      {"HighPeakTrigger.NumStc", {HIGH_PEAK + 0x04, 0xff00}},
      {"HighPeakTrigger.TrigCount", {HIGH_PEAK + 0x08, 0xffffffff}},
      {"HcalEcontDecoder.NumLanes", {DECODER + LUT_SIZE, 0xff}},
      {"HcalEcontDecoder.NumStc", {DECODER + LUT_SIZE, 0xff00}},
      {"CaloLayerCoincidence.EcalLaneMask", {COINC + 0x04, 0x70000}},
      {"CaloLayerCoincidence.NumEcalLanes", {COINC + 0x14, 0xff}}};
  return regs;
}

APxTrig::APxTrig(const std::string& host, int port)
    : mem_(host, port), the_log_{logging::get("APxTrig")} {}

uint32_t APxTrig::lane_base(int lane) const { return RX + 0x100 * (lane + 1); }

int APxTrig::n_lanes() const {
  // HcalDataRx.NumLanes counts the ECal lanes too
  if (n_lanes_ < 0) n_lanes_ = mem_.readMasked(HIGH_PEAK + 0x04, 0xff);
  return n_lanes_;
}

int APxTrig::n_ecal_lanes() const {
  if (n_ecal_lanes_ < 0) {
    n_ecal_lanes_ = mem_.readMasked(RX + 0x01C, 0xff00) - n_lanes();
  }
  return n_ecal_lanes_;
}

int APxTrig::n_stc() const {
  if (n_stc_ < 0) n_stc_ = mem_.readMasked(HIGH_PEAK + 0x04, 0xff00);
  return n_stc_;
}

int APxTrig::n_elinks() const { return ELINKS_PER_LANE * n_lanes(); }

uint32_t APxTrig::fw_version() { return mem_.read(0x0); }

uint32_t APxTrig::trig_count() { return mem_.read(HIGH_PEAK + 0x08); }

int APxTrig::get_self_trigger_count() { return static_cast<int>(trig_count()); }

void APxTrig::enable_single_shot(bool enable) {
  if (enable) {
    PFEXCEPTION_RAISE("NoImpl", "The APx trigger has no single-shot gate.");
  }
}

void APxTrig::reset_decoders() { mem_.write(RX + 0x008, CMD_RESET_DECODERS); }

void APxTrig::arm_aligners() { mem_.write(RX + 0x008, CMD_ARM_ALIGNERS); }

void APxTrig::reset() { reset_alignment(); }

void APxTrig::reset_alignment() {
  reset_decoders();
  // same 2 s as the run control, then wait for the lock
  usleep(2000000);
  for (int lane{0}; lane < n_lanes(); lane++) wait_decoder(lane);
  arm_aligners();
  usleep(500000);
}

void APxTrig::wait_decoder(int lane) {
  int waited_ms = 0;
  while (mem_.readMasked(lane_base(lane) + LANE_STATUS, 0x3) != 0x3) {
    if (waited_ms > DECODER_LOCK_TIMEOUT_MS) {
      pflib_log(warn) << "lane " << lane << " decoder not ready "
                      << DECODER_LOCK_TIMEOUT_MS << " ms after reset";
      break;
    }
    usleep(100000);
    waited_ms += 100;
  }
}

void APxTrig::reset_ecal_decoders() {
  mem_.write(RX + 0x008, CMD_ECAL_RESET_DECODERS);
}

void APxTrig::arm_ecal_aligners() {
  mem_.write(RX + 0x008, CMD_ECAL_ARM_ALIGNERS);
}

void APxTrig::reset_ecal_alignment(int ecal_lane) {
  reset_ecal_decoders();
  usleep(2000000);
  wait_decoder(n_lanes() + ecal_lane);
  arm_ecal_aligners();
  usleep(500000);
}

void APxTrig::reset_coinc_counts() { mem_.writeMasked(COINC, 0x100, 1); }

APxTrig::EcalLaneStatus APxTrig::ecal_lane_status(int ecal_lane) {
  if (ecal_lane < 0 or ecal_lane >= n_ecal_lanes()) {
    PFEXCEPTION_RAISE("BadLane", pflib::utility::string_format(
                                     "no ECal lane %d, the APx firmware has %d",
                                     ecal_lane, n_ecal_lanes()));
  }
  EcalLaneStatus s;
  int lane = n_lanes() + ecal_lane;
  s.link = lane_status(lane);
  uint32_t hold = mem_.read(lane_base(lane) + LANE_BX_HOLD);
  s.bx_offset = hold & 0x7;
  s.bx_locked = (hold & 0x100) != 0;
  s.bx_late = (hold & 0x200) != 0;
  uint64_t base = COINC + 0x100 + 0x20 * ecal_lane;
  s.hits = mem_.read(base + 0x00);
  s.words = mem_.read(base + 0x04);
  s.header_errors = mem_.read(base + 0x08);
  s.nonzero = mem_.read(base + 0x0C);
  s.good = (mem_.read(base + 0x10) & 0x1) != 0;
  return s;
}

void APxTrig::setup_alignment(int delay, uint16_t pattern,
                              uint8_t elinks_to_ignore, bool bypass_pattern) {
  mem_.writeMasked(RX + 0x014, 0xfff, delay);
  mem_.writeMasked(RX + 0x010, 0x7ff, pattern);
  mem_.writeMasked(RX + 0x018, 0x1, bypass_pattern ? 1 : 0);
  for (int lane{0}; lane < n_lanes(); lane++) {
    mem_.writeMasked(lane_base(lane) + LANE_IGNORE, 0x3f, elinks_to_ignore);
  }
}

void APxTrig::get_alignment_setup(int& delay, uint16_t& pattern,
                                  uint8_t& elinks_to_ignore,
                                  bool& bypass_pattern) {
  delay = mem_.readMasked(RX + 0x014, 0xfff);
  pattern = mem_.readMasked(RX + 0x010, 0x7ff);
  bypass_pattern = (mem_.readMasked(RX + 0x018, 0x1) == 1);
  elinks_to_ignore = mem_.readMasked(lane_base(0) + LANE_IGNORE, 0x3f);
}

std::vector<uint32_t> APxTrig::read_capture_buffer(int ilink) {
  if (ilink < 0 or ilink >= n_elinks()) {
    PFEXCEPTION_RAISE(
        "BadLink", pflib::utility::string_format("eLink %d not in 0..%d", ilink,
                                                 n_elinks() - 1));
  }
  uint32_t base = lane_base(ilink / ELINKS_PER_LANE);
  mem_.write(base + LANE_SPY_INDEX, ilink % ELINKS_PER_LANE);
  return {mem_.read(base + LANE_SPY_WORD)};
}

APxTrig::LaneStatus APxTrig::lane_status(int lane) {
  uint32_t base = lane_base(lane);
  LaneStatus s;
  uint32_t status = mem_.read(base + LANE_STATUS);
  s.decoder_ready = (status & 0x1) != 0;
  s.decoder_nreset = (status & 0x2) != 0;
  s.aligned = (status & 0x4) != 0;
  s.fc_clk_rate = mem_.read(base + LANE_RATES + 0x4);
  s.frame_rate = mem_.read(base + LANE_RATES + 0xC);
  s.decoder_err_rate = mem_.read(base + LANE_RATES + 0x10);
  s.fec_err_rate = mem_.read(base + LANE_RATES + 0x14);
  s.aligned_data_rate = mem_.read(base + LANE_RATES + 0x18);
  // 8-bit counters, 4 per word
  uint32_t waiting[2] = {mem_.read(base + LANE_WAITING),
                         mem_.read(base + LANE_WAITING + 4)};
  uint32_t bc0[2] = {mem_.read(base + LANE_BC0),
                     mem_.read(base + LANE_BC0 + 4)};
  for (int j{0}; j < ELINKS_PER_LANE; j++) {
    s.waiting_for_write.push_back((waiting[j / 4] >> (8 * (j % 4))) & 0xff);
    s.bc0_tick_count.push_back((bc0[j / 4] >> (8 * (j % 4))) & 0xff);
  }
  return s;
}

std::map<std::string, uint32_t> APxTrig::get_debug() {
  std::map<std::string, uint32_t> dbg;
  dbg["fw_version"] = fw_version();
  for (const auto& name :
       {"HcalDataRx.RealDataEnabled", "HcalDataRx.UseRealData",
        "HcalDataRx.TimestampDelay", "HcalDataRx.ReadPhase",
        "HcalDataRx.Bc0ReadBx", "HcalRawTrigDaq.LanesAligned",
        "HighPeakTriggerDaq.Aligned", "HighPeakTrigger.VetoMask",
        "HighPeakTrigger.TrigCount"}) {
    dbg[name] = get_register(name);
  }
  for (int lane{0}; lane < n_lanes(); lane++) {
    auto s = lane_status(lane);
    std::string p = pflib::utility::string_format("Lane%d.", lane);
    dbg[p + "DecoderReady"] = s.decoder_ready;
    dbg[p + "Aligned"] = s.aligned;
    dbg[p + "RateFcClk"] = s.fc_clk_rate;
    dbg[p + "RateFrameLatch"] = s.frame_rate;
    dbg[p + "RateDecoderErr"] = s.decoder_err_rate;
    dbg[p + "RateFecErr"] = s.fec_err_rate;
    dbg[p + "RateAlignedData"] = s.aligned_data_rate;
    for (int j{0}; j < ELINKS_PER_LANE; j++) {
      dbg[p + pflib::utility::string_format("Bc0TickCount%d", j)] =
          s.bc0_tick_count[j];
    }
  }
  return dbg;
}

void APxTrig::setup_daq(int pipeline, int econ_id, int samples_per_l1a,
                        int presamples) {
  if (pipeline >= 0) mem_.writeMasked(RAW_DAQ + 0x00, 0xff, pipeline);
  if (samples_per_l1a > 0) {
    mem_.writeMasked(RAW_DAQ + 0x10, 0x7f, samples_per_l1a - 1);
  }
}

void APxTrig::get_daq_setup(int& pipeline, int& econ_id, int& samples_per_l1a,
                            int& presamples) {
  pipeline = mem_.readMasked(RAW_DAQ + 0x00, 0xff);
  samples_per_l1a = mem_.readMasked(RAW_DAQ + 0x10, 0x7f) + 1;
  // no ECON ID or presample setting in the APx raw DAQ
  econ_id = 0;
  presamples = 0;
}

void APxTrig::setup_algo(const std::vector<uint32_t>& parameters) {
  if (parameters.empty()) return;
  mem_.writeMasked(HIGH_PEAK + 0x00, 0xff, parameters[0]);
  int n_thr = std::min<int>(parameters.size() - 1, n_lanes() * n_stc());
  // 4 thresholds per word
  for (int w{0}; w < (n_thr + 3) / 4; w++) {
    uint64_t addr = HIGH_PEAK + 0x40 + 4 * w;
    uint32_t val = mem_.read(addr);
    for (int k{0}; k < 4 and 4 * w + k < n_thr; k++) {
      val &= ~(0xffu << (8 * k));
      val |= (parameters[1 + 4 * w + k] & 0xff) << (8 * k);
    }
    mem_.write(addr, val);
  }
}

std::vector<uint32_t> APxTrig::get_algo_setup() {
  int n_thr = n_lanes() * n_stc();
  // at least 16 thresholds, as TRIG.ALGO expects
  std::vector<uint32_t> params(1 + std::max(n_thr, 16), 0);
  params[0] = mem_.readMasked(HIGH_PEAK + 0x00, 0xff);
  for (int w{0}; w < (n_thr + 3) / 4; w++) {
    uint32_t val = mem_.read(HIGH_PEAK + 0x40 + 4 * w);
    for (int k{0}; k < 4 and 4 * w + k < n_thr; k++) {
      params[1 + 4 * w + k] = (val >> (8 * k)) & 0xff;
    }
  }
  return params;
}

uint32_t APxTrig::get_decoder_lut(uint16_t channel, uint16_t addr) {
  mem_.write(DECODER + LUT_LANE, channel / n_stc());
  mem_.write(DECODER + LUT_CONF,
             ((channel % n_stc()) << 28) | ((addr & 0x1ff) << 16));
  return mem_.read(DECODER + LUT_READ) & 0xffff;
}

void APxTrig::set_decoder_lut(uint16_t channel, uint16_t addr, uint32_t val) {
  mem_.write(DECODER + LUT_LANE, channel / n_stc());
  mem_.write(DECODER + LUT_CONF, ((channel % n_stc()) << 28) |
                                     ((addr & 0x1ff) << 16) | (val & 0xffff));
  mem_.write(DECODER + LUT_WRITE, 1);
}

uint32_t APxTrig::lut_value(uint32_t code, int floor, double scale) {
  // 5E+4M as ldmx_hcal.decode5e4m (no half-LSB offset)
  uint32_t e = (code >> 4) & 0x1f, m = code & 0xf;
  double lin = (e == 0) ? m : static_cast<double>((0x10ull | m) << (e - 1));
  double v = std::round(std::max(lin - floor, 0.) / scale);
  return static_cast<uint32_t>(std::min(v, 65535.));
}

void APxTrig::load_lut(int floor, double scale) {
  int n_ch = n_lanes() * n_stc();
  for (int ch{0}; ch < n_ch; ch++) {
    for (int code{0}; code < LUT_ENTRIES; code++) {
      set_decoder_lut(ch, code, lut_value(code, floor, scale));
    }
  }
}

int APxTrig::verify_lut(int floor, double scale) {
  int n_ch = n_lanes() * n_stc(), errors = 0;
  for (int ch{0}; ch < n_ch; ch++) {
    for (int code{0}; code < LUT_ENTRIES; code++) {
      if (get_decoder_lut(ch, code) != lut_value(code, floor, scale)) errors++;
    }
  }
  return errors;
}

APxTrig::Reg APxTrig::lookup(const std::string& name) const {
  auto it = named_registers().find(name);
  if (it != named_registers().end()) {
    return {it->second.first, it->second.second};
  }
  static const std::regex thr_re{"HighPeakTrigger\\.Threshold\\[([0-9]+)\\]"};
  std::smatch m;
  if (std::regex_match(name, m, thr_re)) {
    int n = std::stoi(m[1]);
    return {HIGH_PEAK + 0x40 + 4 * (n / 4), 0xffu << (8 * (n % 4))};
  }
  static const std::regex ecal_re{
      "CaloLayerCoincidence\\.EcalThreshold\\[([0-2])\\]"};
  if (std::regex_match(name, m, ecal_re)) {
    return {COINC + 0x18, 0xffu << (8 * std::stoi(m[1]))};
  }
  PFEXCEPTION_RAISE("BadRegister", "Unknown APx register '" + name + "'.");
  return {0, 0};
}

bool APxTrig::has_register(const std::string& name) const {
  try {
    lookup(name);
    return true;
  } catch (const pflib::Exception&) {
    return false;
  }
}

uint32_t APxTrig::get_register(const std::string& name) {
  Reg r = lookup(name);
  return mem_.readMasked(r.addr, r.mask);
}

void APxTrig::set_register(const std::string& name, uint32_t val) {
  Reg r = lookup(name);
  mem_.writeMasked(r.addr, r.mask, val);
}

}  // namespace pflib::bittware
