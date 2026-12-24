#include "pflib/bittware/align_econt_apx.h"

#include <unistd.h>

#include <sstream>

#include "pflib/Target.h"

namespace pflib::bittware {

static auto the_log_{pflib::logging::get("align_econt_apx")};

// eTx per ECON-T on the HcalBackplane
static constexpr int N_ETX = 3;
// measured on the HcalBackplane, the same for all links and power-ups
static constexpr int WORD_POSITION = 4;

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

/// arm the APx aligners, link reset the ECON-Ts, wait for alignment
static bool try_align(Target* tgt, APxTrig& apx, bool reset_decoders) {
  if (reset_decoders) {
    apx.reset_alignment();
  } else {
    apx.arm_aligners();
    usleep(500000);
  }
  tgt->fc().linkreset_econs();
  int delay;
  uint16_t pattern;
  uint8_t ignored;
  bool bypass;
  apx.get_alignment_setup(delay, pattern, ignored, bypass);
  // aligned within a few ms, rates update every second
  usleep(1500000);
  bool ok = true;
  for (int lane{0}; lane < apx.n_lanes(); lane++) {
    ok = check_lane(apx, lane, ignored) and ok;
  }
  return ok;
}

void set_econt_word_position(Target* tgt, int iecon) {
  for (int etx{0}; etx < N_ETX; etx++) {
    tgt->econ(iecon).applyParameter(
        "FORMATTERBUFFER", "GLOBAL_ALIGN_SERIALIZER_" + std::to_string(etx),
        WORD_POSITION);
  }
}

bool align_econt_apx(Target* tgt, APxTrig& apx, bool reset_decoders) {
  if (try_align(tgt, apx, reset_decoders)) return true;
  pflib_log(warn) << "TRIG lane not aligned, retry with ResetDecoders";
  return try_align(tgt, apx, true);
}

}  // namespace pflib::bittware
