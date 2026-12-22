#pragma once
#ifndef PFLIB_BITTWARE_APXMEMBLOCK_H
#define PFLIB_BITTWARE_APXMEMBLOCK_H

#include <rogue/interfaces/memory/Master.h>
#include <rogue/protocols/packetizer/CoreV2.h>
#include <rogue/protocols/rssi/Client.h>
#include <rogue/protocols/srp/SrpV3.h>
#include <rogue/protocols/udp/Client.h>

#include <mutex>
#include <string>

#include "pflib/logging/Logging.h"

namespace pflib::bittware {

/**
 * Firmware registers on the APx, reached over ethernet
 *
 * Mimics pyrogue.protocols.UdpRssiPack (packetizer v2, jumbo frames)
 * with an SRPv3 endpoint on destination 0, as the run control does.
 *
 * The connection is only opened on the first register access, since
 * the APx RSSI server takes one client at a time and the run control
 * holds the link while it owns the trigger subsystem.
 */
class APxMemBlock {
 public:
  /**
   * @param[in] hostname IP address of the APx root (e.g. 192.168.10.12)
   * @param[in] port UDP port of the SRP endpoint (8192)
   */
  APxMemBlock(const std::string& hostname, int port);
  ~APxMemBlock();

  /// full 32-bit register read at a byte address
  uint32_t read(uint64_t addr);
  /// full 32-bit register write at a byte address
  void write(uint64_t addr, uint32_t value);
  /// read a register and shift the masked bits down
  uint32_t readMasked(uint64_t addr, uint32_t mask);
  /// read-modify-write of the masked bits
  void writeMasked(uint64_t addr, uint32_t mask, uint32_t value);

  /// is the RSSI link open?
  bool is_open() const;

  const std::string& host() const { return host_; }
  int port() const { return port_; }

 private:
  void connect();
  void transaction(uint64_t addr, uint32_t* data, uint32_t type);

  std::string host_;
  int port_;
  /// UDP client defining host/port
  rogue::protocols::udp::ClientPtr udp_;
  /// RSSI client defining network frame width
  rogue::protocols::rssi::ClientPtr rssi_;
  /// packetizer defining how to construct network packet
  rogue::protocols::packetizer::CoreV2Ptr pack_;
  /// SRPv3 stream frames for SRP hardware endpoints
  rogue::protocols::srp::SrpV3Ptr srp_;
  /// memory master issuing the register transactions
  rogue::interfaces::memory::MasterPtr mast_;
  std::mutex mtx_;
  mutable logging::logger the_log_;
};

}  // namespace pflib::bittware

#endif
