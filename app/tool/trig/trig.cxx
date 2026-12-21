/**
 * @file trig.cxx
 * TRIG menu commands
 */
#include "pflib/TRIG.h"

#include <optional>

#include "../pftool.h"
#include "algo.h"
#include "align.h"
#include "decode_multi_sample.h"
#include "histo.h"
#include "pflib/packing/DecompressAEBM.h"
#include "pflib/packing/EcalECONTSample.h"
#include "pflib/packing/HcalBackplaneECONTPairSample.h"
#include "pflib/packing/TrigPathCaptureFrame.h"
#include "pflib/zcu/zcu_trig.h"
#include "self_trig.h"
#include "timein.h"
#include "watch_run.h"

ENABLE_LOGGING();

void trig_render(Target* tgt) {}

/**
 * Interaction with trigger alignment, capture, and algo
 *
 * ## Commands
 * - RESET : call reset on the TRIG block (TRIG::reset)
 * - EVENT_SPY : readout the last captured event (TRIG::read_event)
 * - PIPELINE : change depth of capture buffer for readout
 * - SAMPLES_PER_L1A : number of samples to readout per l1a
 * - PRESAMPLES : number of "pre-samples" to include in readout
 */
void trig(const std::string& cmd, Target* target) {
  static std::string olink_name;
  pflib::TRIG* trig = target->trig();
  if (trig == 0) return;

  if (cmd == "RESET") {
    trig->reset();
  }
  if (cmd == "STATUS") {
    int pipeline{-1}, econ_id{-1}, samples_per_l1a{-1}, presamples{-1};
    trig->get_daq_setup(pipeline, econ_id, samples_per_l1a, presamples);
    int align_delay{-1};
    uint16_t align_patt{};
    uint8_t elinks_to_ignore{};
    bool bypass_patt{};
    trig->get_alignment_setup(align_delay, align_patt, elinks_to_ignore,
                              bypass_patt);
    printf("settings\n");
    printf(" %20s: %d\n", "pipeline", pipeline);
    printf(" %20s: %d\n", "econ_id", econ_id);
    printf(" %20s: %d\n", "samples_per_l1a", samples_per_l1a);
    printf(" %20s: %d\n", "presamples", presamples);
    printf(" %20s: %d\n", "align delay", align_delay);
    printf(" %20s: 0x%03x\n", "alignment pattern", align_patt);
    printf(" %20s: 0x%02x\n", "elinks to ignore", elinks_to_ignore);
    printf(" %20s: %d\n", "align bypass pattern", bypass_patt);
    printf("status\n");
    printf(" %20s: %d\n", "DAQ event occupancy",
           target->daq().getEventOccupancy());
    for (const auto& [name, val] : trig->get_debug()) {
      printf(" %20s: %d\n", name.c_str(), val);
    }
    for (int ilink = 0; ilink < trig->n_elinks(); ilink++) {
      std::vector<uint32_t> val = trig->read_capture_buffer(ilink);
      printf(" align capture link %d: %08x\n", ilink, val[0]);
    }
  }
  if (cmd == "PIPELINE" or cmd == "SAMPLES_PER_L1A" or cmd == "PRESAMPLES" or
      cmd == "ECONID") {
    int pipeline{-1}, econ_id{-1}, samples_per_l1a{-1}, presamples{-1};
    trig->get_daq_setup(pipeline, econ_id, samples_per_l1a, presamples);
    if (cmd == "PIPELINE") {
      pipeline = pftool::readline_int("pipeline depth: ", pipeline);
    } else if (cmd == "SAMPLES_PER_L1A") {
      samples_per_l1a =
          pftool::readline_int("number of samples per L1A: ", samples_per_l1a);
    } else if (cmd == "PRESAMPLES") {
      presamples = pftool::readline_int("number of pre-samples: ", presamples);
    } else if (cmd == "ECONID") {
      econ_id = pftool::readline_int("set econ id: ", econ_id);
    }
    trig->setup_daq(pipeline, econ_id, samples_per_l1a, presamples);
  }
  if (cmd == "EVENT_SPY") {
    std::vector<uint32_t> event = trig->read_event();
    if (event.empty()) {
      pflib_log(info) << "no event available";
      return;
    }
    for (int iword{0}; iword < event.size(); iword++) {
      uint32_t word{event[iword]};
      printf("%08x\n", word);
    }
    if (pftool::state.readout_config_is_hcal()) {
      using OneL1AFrame = pflib::packing::TrigPathCaptureFrame<
          pflib::packing::HcalBackplaneECONTPairSample>;
      std::vector<OneL1AFrame> frames =
          decode_multi_sample<OneL1AFrame>(trig->get_l1a_per_ror(), event);
      for (int i_l1a{0}; i_l1a < frames.size(); i_l1a++) {
        std::cout << frames[i_l1a] << std::flush;
      }
    } else {
      using OneL1AFrame =
          pflib::packing::TrigPathCaptureFrame<pflib::packing::EcalECONTSample>;
      std::vector<OneL1AFrame> frames =
          decode_multi_sample<OneL1AFrame>(trig->get_l1a_per_ror(), event);
      for (int i_l1a{0}; i_l1a < frames.size(); i_l1a++) {
        std::cout << frames[i_l1a] << std::flush;
      }
    }
  }
}

/**
 * decoder LUT access
 */
void ztrig(const std::string& cmd, Target* tgt) {
  pflib::TRIG* trig = tgt->trig();
  if (!trig) return;

  static uint16_t decoder_lut_addr = 0;
  static int decoder_lut_ch = 0;
  if (cmd == "DECODER_LUT_READ") {
    decoder_lut_ch =
        pftool::readline_int("Channel to read (0-15): ", decoder_lut_ch);
    decoder_lut_addr =
        pftool::readline_int("Encoded Value to Read: ", decoder_lut_addr, true);
    uint32_t val = trig->get_decoder_lut(decoder_lut_ch, decoder_lut_addr);
    printf("%02d 0x%03x : %d\n", decoder_lut_ch, decoder_lut_addr, val);
  }

  if (cmd == "DECODER_LUT_WRITE") {
    decoder_lut_ch =
        pftool::readline_int("Channel to read (0-15): ", decoder_lut_ch);
    decoder_lut_addr = pftool::readline_int(
        "Encoded Value to Write for: ", decoder_lut_addr, true);
    uint32_t val = pftool::readline_int(
        "Value to write: ",
        trig->get_decoder_lut(decoder_lut_ch, decoder_lut_addr));
    trig->set_decoder_lut(decoder_lut_ch, decoder_lut_addr, val);
  }

  if (cmd == "DECODER_LUT_INIT") {
    int divisor =
        pftool::readline_int("Scale to divide decoded values by: ", 1);
    bool show_lut =
        pftool::readline_bool("Show LUT that is being written? ", true);
    decoder_lut_ch = pftool::readline_int("Channel to read (0-15, -1 is all): ",
                                          decoder_lut_ch);
    if (decoder_lut_ch > 15) {
      PFEXCEPTION_RAISE(
          "BadConf",
          "A maximum of 16 (indexed 0-15) trigger channels are available.");
    }
    for (int encoded_val{0}; encoded_val < (1 << 9); encoded_val++) {
      unsigned long full_decoded_val =
          pflib::packing::decompressAEBM<5, 4>(encoded_val) / divisor;
      // the LUT only has an output width of 16 bits, so we saturate
      // if the full decoded val (after dividing out the scale) would
      // be above this limit
      uint32_t lut_decoded_val = 0xffff;
      if (full_decoded_val < (1 << 16)) {
        lut_decoded_val = static_cast<uint32_t>(full_decoded_val);
      }
      if (show_lut) printf("0x%03x : %d\n", encoded_val, lut_decoded_val);
      if (decoder_lut_ch < 0) {
        for (int ch{0}; ch < 16; ch++) {
          trig->set_decoder_lut(ch, encoded_val, lut_decoded_val);
        }
      } else {
        trig->set_decoder_lut(decoder_lut_ch, encoded_val, lut_decoded_val);
      }
    }
  }
}

/**
 * TRIG.SETUP
 *
 * apply the various time offset parameters that were deduced in TIMEIN
 * and SELF_TRIG
 */
void setup(Target* tgt) {
  TimeInSettings::last.init(tgt);
  TimeInSettings::last.l1offset = pftool::readline_int(
      "L1Offset on HGCROC?", TimeInSettings::last.l1offset);
  TimeInSettings::last.pipeline = pftool::readline_int(
      "trig capture pipeline depth?", TimeInSettings::last.pipeline);
  TimeInSettings::last.charge_to_l1a = pftool::readline_int(
      "Calibration to L1A offset?", TimeInSettings::last.charge_to_l1a);
  TimeInSettings::last.apply(tgt);
}

namespace {
// the TRIGGER path is on the ZCU itself or on an APx next to a Bittware,
// the trigger capture readout only on the ZCU
auto menu_trig =
    pftool::menu("TRIG", "TRIGGER functionalities", trig_render,
                 NEED_TRIG | NEED_FIBER)
        ->line("STATUS", "printout trigger settings", trig)
        ->line("PIPELINE", "set the pipeline depth for trigger capture", trig)
        ->line("SAMPLES_PER_L1A", "set number of samples to readout in an L1A",
               trig)
        ->line("PRESAMPLES", "set number of pre-samples in an L1A", trig)
        ->line("ECONID", "set econ id", trig)
        ->line("RESET", "Reset trigger firmware blocks", trig)
        ->line("TIMEIN", "scan delay settings to timein trigger capture",
               timein, ONLY_ZCU)
        ->line("SELF_TRIG", "attempt to trigger on a charge pulse", self_trig,
               ONLY_ZCU)
        ->line(
            "SETUP",
            "apply time offset parameters deduced from TIMEIN and/or SELF_TRIG",
            setup, ONLY_ZCU)
        ->line("WATCH_RUN", "collect data following self-trigger", watch_run,
               ONLY_ZCU)
        ->line("EVENT_SPY", "attempt to read the last captured event", trig,
               ONLY_ZCU)
        ->line("DECODER_LUT_READ", "read a value from the decoding LUT", ztrig)
        ->line("DECODER_LUT_WRITE", "write a value from the decoding LUT",
               ztrig)
        ->line("DECODER_LUT_INIT", "initialize the entire decoding LUT", ztrig);

auto menu_expert =
    menu_trig
        ->submenu("EXPERT", "low-level commands for debugging behavior", 0,
                  ONLY_ZCU)
        ->line("SW_L1A", "send a single L1A from software",
               [](Target* tgt) { tgt->fc().sendL1A(); })
        ->line("SW_ROR", "send a RoR from software",
               [](Target* tgt) { tgt->fc().sendROR(); })
        ->line("ADV", "advance the readout pointers",
               [](Target* tgt) { tgt->daq().advanceLinkReadPtr(); })
        ->line("RESET", "Reset trigger firmware blocks", trig)
        ->line("EVENT_SPY", "attempt to read the last captured event", trig);

auto menu_algo =
    menu_trig->submenu("ALGO", "configure and view trigger algorithm")
        ->line("CONFIG", "configure trigger algorithm parameters", algo)
        ->line("SPY", "view output of trigger algorithm", algo)
        ->line("STATUS",
               "printout algorithm settings and output capture status", algo);

auto menu_align =
    menu_trig->submenu("ALIGN", "debug trigger elink alignment")
        ->line("READ", "view alignment capture buffer after a link reset",
               align, ONLY_ZCU)
        ->line("STATUS", "printout settings and status", trig)
        ->line("RESET", "reset link aligner firmware block", align)
        ->line("SETUP", "all-link capture delay", align);

auto menu_histo =
    menu_trig
        ->submenu("HISTO", "view and debug firmware histograms", 0, ONLY_ZCU)
        ->line("READ", "read a histogram of an STC", histo)
        ->line("DEBUG", "fill a known value into a test histogram", histo)
        ->line("CLEAR", "clear all of the histograms", histo)
        ->line("DUMP", "print out all histograms at once", histo);
}  // namespace
