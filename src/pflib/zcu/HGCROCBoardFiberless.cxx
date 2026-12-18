#include <unistd.h>

#include <iostream>
#include <memory>

#include "pflib/Bias.h"
#include "pflib/Exception.h"
#include "pflib/GPIO.h"
#include "pflib/HcalTarget.h"
#include "pflib/I2C_Linux.h"
#include "pflib/logging/Logging.h"
#include "pflib/packing/DAQSampleHeader.h"
#include "pflib/packing/ECONDFormatter.h"
#include "pflib/packing/Hex.h"
#include "pflib/utility/string_format.h"
#include "pflib/zcu/UIO.h"
using pflib::packing::hex;

namespace pflib {

/**
 * decode status word from event buffer
 *
 * written into the firmware in evt_buffer.v
 */
class EvtBufferStatus {
  uint32_t word_;

 public:
  EvtBufferStatus(uint32_t w) : word_{w} {}
  uint32_t occupancy() const { return word_ & 0xff; }
  bool full() const { return ((word_ >> 8) & 0b1) == 1; }
  bool empty() const { return ((word_ >> 9) & 0b1) == 1; }
  int r_sel() const { return ((word_ >> 10) & 0b1); }
  int w_sel() const { return ((word_ >> 11) & 0b1); }
  bool a_full() const { return ((word_ >> 16) & 0x1) == 1; }
  bool a_empty() const { return ((word_ >> 17) & 0x1) == 1; }
  uint32_t a_occupancy() const { return ((word_ >> 18) & 0xf); }
  bool b_full() const { return ((word_ >> 22) & 0x1) == 1; }
  bool b_empty() const { return ((word_ >> 23) & 0x1) == 1; }
  uint32_t b_occupancy() const { return ((word_ >> 24) & 0xf); }
  friend std::ostream& operator<<(std::ostream& o,
                                  const EvtBufferStatus& self) {
    o << self.occupancy();
    if (self.full()) o << " FULL";
    if (self.empty()) o << " EMPTY";
    o << " r_sel: " << (self.r_sel() == 0 ? "a" : "b");
    o << " w_sel: " << (self.w_sel() == 0 ? "a" : "b");
    o << " a_status: (" << self.a_occupancy();
    if (self.a_full()) o << " FULL";
    if (self.a_empty()) o << " EMPTY";
    o << ")";
    o << " b_status: (" << self.b_occupancy();
    if (self.b_full()) o << " FULL";
    if (self.b_empty()) o << " EMPTY";
    o << ")";
    return o;
  }
};

/**
 * Without intermediate boards, we can join the Elinks and DAQ
 * roles into one structure that the target can hold.
 */
class FiberlessCapture : public Elinks, public DAQ {
  mutable logging::logger the_log_{logging::get("fiberless_capture")};

 public:
  FiberlessCapture();
  virtual int getBitslip(int ilink) final;
  virtual uint32_t getStatusRaw(int ilink) final { return 0; }
  virtual void setBitslip(int ilink, int bitslip) final;
  virtual std::vector<uint32_t> spy(int ilink, bool new_capture) final;
  virtual void clearErrorCounters(int ilink) final {}
  virtual void resetHard() final {}
  virtual void setAlignPhase(int ilink, int phase) final;
  virtual int getAlignPhase(int ilink) final;

  // DAQ-related
  virtual void reset() final;
  virtual int getEventOccupancy() final;
  virtual void setupLink(int ilink, int l1a_delay, int l1a_capture_width) final;
  virtual void getLinkSetup(int ilink, int& l1a_delay,
                            int& l1a_capture_width) final;
  virtual void bufferStatus(int ilink, bool& empty, bool& full) final;
  virtual void setup(int econid, int samples_per_ror, int soi = -1) final;
  virtual std::vector<uint32_t> getLinkData(int ilink) final;
  virtual void advanceLinkReadPtr() final;
  virtual std::map<std::string, uint32_t> get_debug(uint32_t) final;

 private:
  int ctl_for(int ilink) {
    if (ilink < 2)
      return 4 + ilink;
    else
      return 4 + 4 + (ilink - 2);
  }
  UIO uio_;
  std::vector<int> l1a_capture_width_;
  uint16_t fw_version_;
};

static const uint32_t MASK_CAPTURE_WIDTH = 0x3F000000;
static const uint32_t MASK_CAPTURE_DELAY = 0x00FF0000;
static const uint32_t MASK_BITSLIP = 0x00003E00;
static const uint32_t MASK_PHASE = 0x000001FF;

static const uint32_t MASK_RESET_BUFFER = 0x00010000;
static const uint32_t MASK_ADVANCE_FIFO = 0x00020000;
static const uint32_t MASK_SOFTWARE_L1A = 0x00040000;

static const uint32_t MASK_OCCUPANCY = 0x000000FF;
static const uint32_t MASK_BUFFER_FULL = 0x00000100;
static const uint32_t MASK_BUFFER_EMPTY = 0x00000200;

static const uint32_t MASK_COUNT_ADV = 0xffff0000;
static const uint32_t MASK_COUNT_L1A = 0x0000ffff;
static const uint32_t MASK_VERSION = 0x0000ffff;

static const size_t ADDR_TOP_CTL = 0x0;
static const size_t ADDR_COUNTERS = 0x22;
static const size_t ADDR_VERSION = 0x20;
static const size_t ADDR_LINK_STATUS_BASE = 0x26;
static const size_t ADDR_OFFSET_BUFSTATUS = 1;

FiberlessCapture::FiberlessCapture()
    : Elinks(6), DAQ(6), uio_("ldmx_buffer", 16 * 4096) {
  fw_version_ = uio_.readMasked(ADDR_VERSION, MASK_VERSION);
  pflib_log(debug) << "fw version: 0x" << hex(fw_version_) << std::endl;
}

int FiberlessCapture::getBitslip(int ilink) {
  int ictl = ctl_for(ilink);
  return uio_.readMasked(ictl, MASK_BITSLIP);
}

void FiberlessCapture::setBitslip(int ilink, int bitslip) {
  int ictl = ctl_for(ilink);
  uio_.writeMasked(ictl, MASK_BITSLIP, bitslip);
}

void FiberlessCapture::setAlignPhase(int ilink, int phase) {
  int ictl = ctl_for(ilink);
  uio_.writeMasked(ictl, MASK_PHASE, phase);
}

int FiberlessCapture::getAlignPhase(int ilink) {
  int ictl = ctl_for(ilink);
  return uio_.readMasked(ictl, MASK_PHASE);
}

std::vector<uint32_t> FiberlessCapture::spy(int ilink, bool _new_capture) {
  /// new_capture is ignored in this hardware setup
  std::vector<uint32_t> rv;
  int spy_addr = ADDR_LINK_STATUS_BASE + 2 * ilink;
  rv.push_back(uio_.read(spy_addr));
  return rv;
}

void FiberlessCapture::reset() {
  uio_.rmw(ADDR_TOP_CTL, MASK_RESET_BUFFER, MASK_RESET_BUFFER);
}
int FiberlessCapture::getEventOccupancy() {
  // using link 0 for occupancy
  // but the link's "event" buffer is actually counting _samples_
  // we need to divide out the number of L1As we sent
  return uio_.readMasked(ADDR_LINK_STATUS_BASE + ADDR_OFFSET_BUFSTATUS,
                         MASK_OCCUPANCY) /
         samples_per_ror();
}
void FiberlessCapture::setupLink(int ilink, int l1a_delay,
                                 int l1a_capture_width) {
  int ictl = ctl_for(ilink);
  // gather lengths if we don't have them
  if (l1a_capture_width_.empty()) {
    int a, b;
    for (int i = 0; i < DAQ::nlinks(); i++) {
      getLinkSetup(i, a, b);
      l1a_capture_width_.push_back(b);
    }
  }
  l1a_capture_width_[ilink] = l1a_capture_width;

  uio_.writeMasked(ictl, MASK_CAPTURE_DELAY, l1a_delay);
  uio_.writeMasked(ictl, MASK_CAPTURE_WIDTH, l1a_capture_width);
}
void FiberlessCapture::getLinkSetup(int ilink, int& l1a_delay,
                                    int& l1a_capture_width) {
  int ictl = ctl_for(ilink);
  l1a_delay = uio_.readMasked(ictl, MASK_CAPTURE_DELAY);
  l1a_capture_width = uio_.readMasked(ictl, MASK_CAPTURE_WIDTH);
}
void FiberlessCapture::setup(int econid, int samples_per_ror, int soi) {
  if (fw_version_ < 0x2000 and samples_per_ror > 1) {
    pflib_log(warn) << "FW Version 0x" << std::hex << fw_version_ << std::dec
                    << " is too old to support multi-sampling.";
    samples_per_ror = 1;
  }
  DAQ::setup(econid, samples_per_ror, soi);
}
void FiberlessCapture::bufferStatus(int ilink, bool& empty, bool& full) {
  empty = true;
  full = true;  // implausible
  if (ilink < 0 || ilink >= DAQ::nlinks()) return;
  pflib_log(debug) << ilink << " buffer status: "
                   << EvtBufferStatus(uio_.read(ADDR_LINK_STATUS_BASE +
                                                ADDR_OFFSET_BUFSTATUS +
                                                ilink * 2));
  uint32_t ifl =
      uio_.readMasked(ADDR_LINK_STATUS_BASE + ADDR_OFFSET_BUFSTATUS + ilink * 2,
                      MASK_BUFFER_FULL);
  uint32_t iemp =
      uio_.readMasked(ADDR_LINK_STATUS_BASE + ADDR_OFFSET_BUFSTATUS + ilink * 2,
                      MASK_BUFFER_EMPTY);
  empty = (iemp != 0);
  full = (ifl != 0);
}

std::vector<uint32_t> FiberlessCapture::getLinkData(int ilink) {
  std::vector<uint32_t> rv;
  if (ilink < 0 || ilink >= DAQ::nlinks()) return rv;
  // gather lengths if we don't have them
  if (l1a_capture_width_.empty()) {
    int a, b;
    for (int i = 0; i < DAQ::nlinks(); i++) {
      getLinkSetup(i, a, b);
      l1a_capture_width_.push_back(b);
    }
  }

  size_t addr = 0x200 | (ilink << 6);
  // printf("%d %d %x\n", ilink, addr, addr);
  for (size_t i = 0; i < l1a_capture_width_[ilink]; i++)
    rv.push_back(uio_.read(addr + i));
  return rv;
}

void FiberlessCapture::advanceLinkReadPtr() {
  /// warn if advancing on empty buffer...
  bool empty, _full;
  bufferStatus(0, empty, _full);
  if (empty) {
    pflib_log(warn) << "advancing on empty buffer";
  }
  /// but always advance pointer, expect user to know what they're doing
  uio_.rmw(ADDR_TOP_CTL, MASK_ADVANCE_FIFO, MASK_ADVANCE_FIFO);
}

std::map<std::string, uint32_t> FiberlessCapture::get_debug(uint32_t ask) {
  using pflib::utility::string_format;
  std::map<std::string, uint32_t> dbg;
  dbg["COUNT_ADV"] = uio_.readMasked(ADDR_COUNTERS, MASK_COUNT_ADV);
  dbg["COUNT_L1A_BUFFER"] = uio_.readMasked(ADDR_COUNTERS, MASK_COUNT_L1A);
  for (int ilink{0}; ilink < 6; ilink++) {
    uint32_t buff_status_reg = uio_.read(ADDR_LINK_STATUS_BASE + 2 * ilink + 1);
    pflib_log(debug) << "link " << ilink
                     << " buffer status: " << EvtBufferStatus(buff_status_reg);
    dbg[string_format("LINK%d_BUFFER_STATUS_REG", ilink)] = buff_status_reg;
  }
  return dbg;
}

class HcalFiberless : public HcalTarget {
 public:
  static constexpr const char* GPO_HGCROC_RESET_HARD = "HGCROC_HARD_RSTB";
  static constexpr const char* GPO_HGCROC_RESET_SOFT = "HGCROC_SOFT_RSTB";
  static constexpr const char* GPO_HGCROC_RESET_I2C = "HGCROC_RSTB_I2C";

  const std::vector<std::pair<int, int>>& getHardwareRocErxMappingDAQ()
      override {
    // implementing a "null" mapping for the fiberless connection even
    // though it doesn't have ECONs so that all DAQ logic can flow through
    // the SingleECONDMapping
    static const std::vector<std::pair<int, int>> THE_MAP = {{0, 1}};
    return THE_MAP;
  }

  const std::vector<std::pair<int, std::vector<int>>>&
  getHardwareRocErxMappingTRG() override {
    PFEXCEPTION_RAISE("Invalid", "No ECONs connected for Fiberless targets.");
  }

  Bias& bias(int which) override {
    if (which == 0) return *bias_;
    PFEXCEPTION_RAISE("NoMore",
                      "Only one bias board (index=0) for fiberless setup.");
  }
  virtual ROC& roc(int which) override {
    if (which == 0) return *roc_;
    PFEXCEPTION_RAISE("NoMore", "Only one ROC (index=0) for fiberless setup.");
  }
  virtual ECON& econ(int which) override {
    PFEXCEPTION_RAISE("InvalidECONid",
                      "No ECONs connected for Fiberless targets.");
  }
  virtual void hardResetECONs() override {
    PFEXCEPTION_RAISE("Invalid", "No ECONs connected for Fiberless targets.");
  }
  virtual void softResetECON(int which = -1) override {
    PFEXCEPTION_RAISE("Invalid", "No ECONs connected for Fiberless targets.");
  }
  virtual GPIO& gpio() { return *gpio_; }
  virtual int nrocs() override { return 1; }
  virtual bool have_roc(int i) const override { return (i == 0); }
  virtual std::vector<int> roc_ids() const override { return {0}; }
  virtual int necons() override { return 0; }
  virtual bool have_econ(int iecon) const override { return false; }
  virtual std::vector<int> econ_ids() const override { return {}; }

  HcalFiberless() {
    auto i2croc = std::shared_ptr<I2C>(new I2C_Linux("/dev/i2c-24"));
    if (not i2croc) {
      PFEXCEPTION_RAISE("I2CError", "Could not open ROC I2C bus");
    }
    auto i2cboard = std::shared_ptr<I2C>(new I2C_Linux("/dev/i2c-23"));
    if (not i2cboard) {
      PFEXCEPTION_RAISE("I2CError", "Could not open bias I2C bus");
    }

    roc_ = std::make_unique<ROC>(i2croc, 0x20, "sipm_rocv3b");
    bias_ =
        std::make_unique<Bias>(i2cboard, i2cboard, false /*use bias cache*/);

    gpio_.reset(make_GPIO_HcalHGCROCZCU());

    // should already be done, but be SURE
    gpio_->setGPO(GPO_HGCROC_RESET_HARD, true);
    gpio_->setGPO(GPO_HGCROC_RESET_SOFT, true);
    gpio_->setGPO(GPO_HGCROC_RESET_I2C, true);

    capture_ = std::make_shared<FiberlessCapture>();

    i2c_["HGCROC"] = i2croc;
    i2c_["BOARD"] = i2cboard;
    i2c_["BIAS"] = i2cboard;

    fc_ = std::shared_ptr<FastControl>(make_FastControlCMS_MMap());

    // the FC block in the firmware keeps a copy of the number of L1A per RoR
    // so we copy that into the DAQ setup here to make sure they stay in sync
    // between software runs
    capture_->setup(capture_->econid(), fc_->getL1AperROR(), capture_->soi());
  }

  virtual void hardResetROCs() override {
    gpio_->setGPO(GPO_HGCROC_RESET_HARD, false);  // active low
    gpio_->setGPO(GPO_HGCROC_RESET_I2C, false);   // active low
    usleep(10);
    gpio_->setGPO(GPO_HGCROC_RESET_HARD, true);  // active low
    gpio_->setGPO(GPO_HGCROC_RESET_I2C, true);   // active low
  }

  virtual void softResetROC(int which) override {
    gpio_->setGPO(GPO_HGCROC_RESET_SOFT, false);  // active low
    gpio_->setGPO(GPO_HGCROC_RESET_SOFT, true);   // active low
  }

  virtual Elinks& elinks() override { return *capture_; }
  virtual DAQ& daq() override { return *capture_; }
  virtual FastControl& fc() override { return *fc_; }
  virtual void setup_run(int run, Target::DaqFormat format, int contrib_id);
  virtual std::vector<uint32_t> read_event();

 public:
  std::unique_ptr<GPIO> gpio_;
  std::shared_ptr<FastControl> fc_;
  std::shared_ptr<FiberlessCapture> capture_;
  std::unique_ptr<ROC> roc_;
  std::unique_ptr<Bias> bias_;
  int run_;
  Target::DaqFormat daqformat_;
  int contribid_;
  packing::ECONDFormatter formatter_{true};
};

static const int SUBSYSTEM_ID_HCAL_DAQ = 0x07;

void HcalFiberless::setup_run(int run, DaqFormat format, int contrib_id) {
  run_ = run;
  daqformat_ = format;
  if (contrib_id < 0)
    contribid_ = 255;
  else
    contribid_ = contrib_id & 0xFF;
  daq().reset();
  fc().clear_run();
}

std::vector<uint32_t> HcalFiberless::read_event() {
  std::vector<uint32_t> buffer;
  if (has_event()) {
    switch (daqformat_) {
      case DaqFormat::SIMPLEROC: {
        for (int il1a = 0; il1a < daq().samples_per_ror(); il1a++) {
          buffer.push_back(0x11888811);
          buffer.push_back(0xbeef2025);

          buffer.push_back(0);  // come back to this
          for (int i = 0; i < (daq().nlinks() + 1) / 2; i++)
            buffer.push_back(0);  // come back to this
          size_t len_total = buffer.size() - 2;

          for (int i = 0; i < daq().nlinks(); i++) {
            std::vector<uint32_t> data = daq().getLinkData(i);
            if (i >= 2) {  // trigger links
              uint32_t theader = 0x30000000 | ((i - 2)) | (data.size() << 8);
              data.insert(data.begin(), theader);
            }
            size_t len = data.size();
            len_total += len;
            buffer.insert(buffer.end(), data.begin(), data.end());
            // insert the subpacket length
            if (i % 2)
              buffer[2 + 1 + i / 2] |= (len << 16);
            else
              buffer[2 + 1 + i / 2] |= (len);
          }
          // record the total length
          buffer[2] |= len_total;
          buffer.push_back(0xd07e2025);
          buffer.push_back(0x12345678);
          daq().advanceLinkReadPtr();
        }
      } break;
      case DaqFormat::ECOND_SW_HEADERS: {
        for (int il1a = 0; il1a < daq().samples_per_ror(); il1a++) {
          // assume that the EBO of the two links output by the single HGCROC
          // are in agreement, so we just peak at the header of link 0
          // to get the event, bx, and orbit numbers.
          auto link0_data = daq().getLinkData(0);
          formatter_.startEvent((link0_data[0] >> 16) & 0xfff,  // bx
                                (link0_data[0] >> 10) & 0x3f,   // event
                                (link0_data[0] >> 7) & 0x7      // orbit
          );
          formatter_.add_elink_packet(0, link0_data);
          formatter_.add_elink_packet(1, daq().getLinkData(1));
          formatter_.finishEvent();

          // add header giving specs around ECOND packet
          buffer.push_back(pflib::packing::DAQSampleHeader{
              .version = 1,
              .econd_id = static_cast<uint32_t>(daq().econid()),
              .i_l1a = static_cast<uint32_t>(il1a),
              .is_soi = (il1a == daq().soi()),
              .econd_len = static_cast<uint32_t>(formatter_.getPacket().size())}
                               .to());

          // insert ECOND packet into buffer
          buffer.insert(buffer.end(), formatter_.getPacket().begin(),
                        formatter_.getPacket().end());

          // advance L1A pointer
          daq().advanceLinkReadPtr();
        }
        // add a special "header" to mark that we have no more ECON packets
        buffer.push_back(pflib::packing::DAQSampleHeader::ending_trailer());
      } break;
      default: {
        PFEXCEPTION_RAISE("NoImpl", "DaqFormat provided is not implemented");
      }
    }
  }
  return buffer;
}

Target* makeTargetFiberless() { return new HcalFiberless(); }

}  // namespace pflib
