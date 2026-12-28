#pragma once
#ifndef PFLIB_BITTWARE_APXTRIG_H
#define PFLIB_BITTWARE_APXTRIG_H

#include <map>
#include <string>
#include <vector>

#include "pflib/TRIG.h"
#include "pflib/bittware/APxMemBlock.h"
#include "pflib/logging/Logging.h"

namespace pflib::bittware {

/**
 * HCal trigger path on the APx (Esa26HcalAPx), over ethernet
 *
 * Register map from ldmx-firmware ldmx_hcal (HcalAppCore at 0x8000_0000):
 * HcalDataRx (TRIG lpGBT decoders and eLink aligners), HcalEcontDecoder
 * (STC linearization LUT), HcalHighPeakTrigger (thresholds, veto) and
 * HcalRawTrigDaq (raw readout window).
 *
 * The raw and algorithm DAQ streams leave the APx on the DATA port to the
 * run control event builder, so the sample readout functions here return
 * nothing.
 *
 * The aligner spy captures AlignCaptureWait BX after ArmAligners, so
 * reset_alignment() must come before the ECON-T link reset.
 */
class APxTrig : public TRIG {
 public:
  /// eLinks of one TRIG lpGBT lane (2 ECON-Ts x 3 eTx)
  static constexpr int ELINKS_PER_LANE = 6;
  /// default UDP port of the SRP endpoint on the APx
  static constexpr int DEFAULT_SRP_PORT = 8192;

  APxTrig(const std::string& host, int port = DEFAULT_SRP_PORT);

  /// same as reset_alignment
  void reset() override;
  int n_elinks() const override;

  /// ResetDecoders, wait for the decoders to lock, then ArmAligners
  void reset_alignment() override;
  void setup_alignment(int delay, uint16_t pattern, uint8_t elinks_to_ignore,
                       bool bypass_pattern) override;
  void get_alignment_setup(int& delay, uint16_t& pattern,
                           uint8_t& elinks_to_ignore,
                           bool& bypass_pattern) override;
  /// spy word of the eLink (ilink = lane*6 + eLink)
  std::vector<uint32_t> read_capture_buffer(int ilink) override;

  std::map<std::string, uint32_t> get_debug() override;

  /// pipeline -> raw DAQ WindowDelay, samples_per_l1a -> WindowSize
  void setup_daq(int pipeline, int econ_id, int samples_per_l1a,
                 int presamples) override;
  void get_daq_setup(int& pipeline, int& econ_id, int& samples_per_l1a,
                     int& presamples) override;
  bool is_sample_available() override { return false; }
  std::vector<uint32_t> read_sample() override { return {}; }

  /// parameters: [0] veto mask, [1+n] threshold of STC n (0 disables)
  void setup_algo(const std::vector<uint32_t>& parameters) override;
  std::vector<uint32_t> get_algo_setup() override;
  bool is_algo_output_available() override { return false; }
  std::vector<uint32_t> read_algo_output_sample() override { return {}; }

  /// channel = lane*n_stc() + STC within the lane
  uint32_t get_decoder_lut(uint16_t channel, uint16_t addr) override;
  void set_decoder_lut(uint16_t channel, uint16_t addr, uint32_t val) override;

  /// no single-shot gate in the APx firmware
  bool has_single_shot() const override { return false; }
  bool get_enable_single_shot() override { return false; }
  /// high-peak triggers since the last fast-control reset
  int get_self_trigger_count() override;
  void enable_single_shot(bool enable = true) override;
  bool single_shot_fired() override { return false; }
  void reset_single_shot() override {}

  /// pulse ResetDecoders (lpGBT decoders and aligners of all lanes)
  void reset_decoders();
  /// pulse ArmAligners (re-capture the spy, restart eLink alignment)
  void arm_aligners();

  /// HCal lanes, the ECal lanes come after them
  int n_lanes() const;
  /// ECal lanes, 0 for firmware without them
  int n_ecal_lanes() const;
  /// STCs per lane
  int n_stc() const;
  uint32_t trig_count();
  /// AxiVersion FpgaVersion
  uint32_t fw_version();

  /// status of one TRIG lpGBT lane
  struct LaneStatus {
    bool decoder_ready, decoder_nreset, aligned;
    uint32_t fc_clk_rate, frame_rate, decoder_err_rate, fec_err_rate,
        aligned_data_rate;
    std::vector<int> waiting_for_write, bc0_tick_count;
  };
  LaneStatus lane_status(int lane = 0);

  /// pulse EcalResetDecoders and EcalArmAligners, all ECal lanes
  void reset_ecal_decoders();
  void arm_ecal_aligners();
  /// as reset_alignment for the ECal lanes, waits for the given one
  void reset_ecal_alignment(int ecal_lane);

  /// status of one ECal lane, the counts are since reset_coinc_counts
  struct EcalLaneStatus {
    LaneStatus link;
    /// BX headers in sequence
    bool good;
    int bx_offset;
    bool bx_locked, bx_late;
    uint32_t hits, words, header_errors, nonzero;
  };
  EcalLaneStatus ecal_lane_status(int ecal_lane);
  /// clear all counters of CaloLayerCoincidence
  void reset_coinc_counts();

  /**
   * named register access, names as in the ldmx_hcal device tree
   * below HcalAppCore, e.g. HcalDataRx.UseRealData or
   * HighPeakTrigger.Threshold[4]
   */
  bool has_register(const std::string& name) const;
  uint32_t get_register(const std::string& name);
  void set_register(const std::string& name, uint32_t val);

  /**
   * LUT value of one encoded 5E+4M STC sum, as HcalTrig.py load-lut:
   * linearized, minus floor, divided by scale, saturating at 0xFFFF
   */
  static uint32_t lut_value(uint32_t code, int floor, double scale = 1.0);
  /// write the LUT of every lane and STC channel
  void load_lut(int floor, double scale = 1.0);
  /// read back every LUT and return the number of mismatched entries
  int verify_lut(int floor, double scale = 1.0);

  APxMemBlock& mem() { return mem_; }

 private:
  struct Reg {
    uint64_t addr;
    uint32_t mask;
  };
  Reg lookup(const std::string& name) const;
  uint32_t lane_base(int lane) const;
  void wait_decoder(int lane);

  mutable APxMemBlock mem_;
  mutable int n_lanes_{-1}, n_ecal_lanes_{-1}, n_stc_{-1};
  mutable logging::logger the_log_;
};

}  // namespace pflib::bittware

#endif
