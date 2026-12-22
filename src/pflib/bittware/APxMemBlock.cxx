#include "pflib/bittware/APxMemBlock.h"

#ifdef NEED_ROGUE_NUMPY
// defines the numpy symbol that librogue-core leaves undefined
#include <rogue/numpy.h>
#endif
#include <rogue/Helpers.h>
#include <rogue/interfaces/memory/Constants.h>
#include <rogue/protocols/packetizer/Application.h>
#include <rogue/protocols/packetizer/Transport.h>
#include <rogue/protocols/rssi/Application.h>
#include <rogue/protocols/rssi/Transport.h>
#include <unistd.h>

#include "pflib/Exception.h"
#include "pflib/utility/string_format.h"

namespace pflib::bittware {

// seconds to wait for the RSSI link to open
static const int RSSI_OPEN_TIMEOUT_S = 5;
// register transaction timeout in microseconds
static const uint64_t TRANSACTION_TIMEOUT_US = 1000000;

static int first_bit_set(uint32_t mask) {
  for (int i = 0; i < 32; i++)
    if ((mask & (1u << i)) != 0) return i;
  return 32;
}

APxMemBlock::APxMemBlock(const std::string& hostname, int port)
    : host_{hostname}, port_{port}, the_log_{logging::get("APxMemBlock")} {}

APxMemBlock::~APxMemBlock() {
  try {
    if (rssi_) rssi_->stop();
    if (udp_) udp_->stop();
  } catch (...) {
  }
}

bool APxMemBlock::is_open() const { return rssi_ and rssi_->getOpen(); }

void APxMemBlock::connect() {
  if (rssi_) return;
  pflib_log(info) << "connecting to APx " << host_ << ":" << port_;
  udp_ = rogue::protocols::udp::Client::create(host_, port_,
                                               true /* jumbo frames */);
  // same segment size as pyrogue UdpRssiPack
  rssi_ = rogue::protocols::rssi::Client::create(udp_->maxPayload() - 8);
  pack_ = rogue::protocols::packetizer::CoreV2::create(
      false /* in CRC check */, true /* out CRC gen */, true /* en SSI */);
  srp_ = rogue::protocols::srp::SrpV3::create();
  mast_ = rogue::interfaces::memory::Master::create();
  mast_->setTimeout(TRANSACTION_TIMEOUT_US);

  // UDP <-> RSSI <-> Packetizer <-> SRP <- Master
  rogueStreamConnectBiDir(udp_, rssi_->transport());
  rogueStreamConnectBiDir(rssi_->application(), pack_->transport());
  rogueStreamConnectBiDir(pack_->application(0), srp_);
  rogueBusConnect(mast_, srp_);

  rssi_->start();
  int n_wait = 0;
  while (not rssi_->getOpen()) {
    usleep(10000);
    if (++n_wait > RSSI_OPEN_TIMEOUT_S * 100) {
      rssi_->stop();
      udp_->stop();
      rssi_.reset();
      PFEXCEPTION_RAISE(
          "APxConnect",
          pflib::utility::string_format(
              "RSSI link to APx %s:%d did not open in %d s (APx down, or "
              "another client such as run control holds the link)",
              host_.c_str(), port_, RSSI_OPEN_TIMEOUT_S));
    }
  }
  // as in UdpRssiPack._start
  usleep(250000);
  udp_->setRxBufferCount(rssi_->curMaxBuffers());
  pflib_log(debug) << "RSSI link open";
}

void APxMemBlock::transaction(uint64_t addr, uint32_t* data, uint32_t type) {
  std::lock_guard<std::mutex> lock(mtx_);
  connect();
  mast_->clearError();
  uint32_t id = mast_->reqTransaction(addr, 4, data, type);
  mast_->waitTransaction(id);
  std::string err = mast_->getError();
  if (not err.empty()) {
    mast_->clearError();
    PFEXCEPTION_RAISE(
        "APxTransaction",
        pflib::utility::string_format(
            "%s of APx address 0x%08lx failed: %s",
            (type == rogue::interfaces::memory::Read ? "read" : "write"),
            static_cast<unsigned long>(addr), err.c_str()));
  }
}

uint32_t APxMemBlock::read(uint64_t addr) {
  uint32_t val{0};
  transaction(addr, &val, rogue::interfaces::memory::Read);
  return val;
}

void APxMemBlock::write(uint64_t addr, uint32_t value) {
  transaction(addr, &value, rogue::interfaces::memory::Write);
}

uint32_t APxMemBlock::readMasked(uint64_t addr, uint32_t mask) {
  return (read(addr) & mask) >> first_bit_set(mask);
}

void APxMemBlock::writeMasked(uint64_t addr, uint32_t mask, uint32_t value) {
  uint32_t val = read(addr);
  val = (val & ~mask) | ((value << first_bit_set(mask)) & mask);
  write(addr, val);
}

}  // namespace pflib::bittware
