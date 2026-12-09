#ifndef PFLIB_ECON_H_INCLUDED
#define PFLIB_ECON_H_INCLUDED

#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "pflib/Compile.h"
#include "pflib/I2C.h"
#include "pflib/TempParameters.h"
#include "pflib/logging/Logging.h"

namespace pflib {

/**
 * @class ECON setup
 */
class ECON {
 public:
  ECON(std::shared_ptr<I2C> i2c, uint8_t econ_base_addr,
       const std::string& type_version);

  ECON(const ECON&) = delete;
  ECON& operator=(const ECON&) = delete;

  /** valid types are "econd" and "econt" */
  const std::string& type() const { return type_; }
  void setRunMode(bool active = true, int edgesel = -1, int fcmd_invert = -1);
  int getPUSMRunValue();
  int getPUSMStateValue();
  bool isRunMode();
  /// get the number of readout links that are enabled
  int nLinks();

  std::vector<uint8_t> getValues(int reg_addr, int nbytes);
  void setValue(int reg_addr, uint64_t value, int nbytes);
  /**
   * Write bytes starting at reg_addr and read them back
   *
   * A mismatch is rewritten once; if it persists, ECONWriteMismatch is
   * raised. Write-only registers are not read back.
   */
  void setValues(int reg_addr, const std::vector<uint8_t>& values);

  void setRegisters(const std::map<int, std::map<int, uint8_t>>& registers);
  void loadParameters(const std::string& file_path, bool prepend_defaults);
  std::map<int, std::map<int, uint8_t>> getRegisters(
      const std::map<int, std::map<int, uint8_t>>& selected);
  std::map<int, std::map<int, uint8_t>> applyParameters(
      const std::map<std::string, std::map<std::string, uint64_t>>& parameters);
  void applyParameter(const std::string& page, const std::string& param,
                      const uint64_t& val);

  std::map<std::string, std::map<std::string, uint64_t>> readParameters(
      const std::map<std::string, std::map<std::string, uint64_t>>& parameters,
      bool print_values = true);
  std::map<std::string, std::map<std::string, uint64_t>> readParameters(
      const std::string& file_path);
  uint64_t readParameter(const std::string& page, const std::string& param,
                         bool print_values = false);

  void dumpSettings(const std::string& filename, bool should_decompile);

  /// print a status message to screen
  void print_status();
  
  /// register address -> {value on the chip, wanted value}
  using RegisterDiff = std::map<int, std::pair<uint8_t, uint8_t>>;

  /**
   * Compare the chip with settings files applied in order
   *
   * The registers the files touch are read, the files are compiled onto
   * a copy and the registers that would change are returned. ZS pages
   * are allowed on the ECON-D. Differences are read again before they
   * are reported.
   *
   * @param[in] files YAML settings files in the order they were applied
   * @return registers that differ from the files
   */
  RegisterDiff compareParameters(const std::vector<std::string>& files);

  /// write the wanted values of the registers that differ
  void repair(const RegisterDiff& diff);

  /// names of the parameters with any of bits in a register
  std::vector<std::string> describe(int addr, uint8_t bits);

  TempParameters<ECON>::Builder testParameters();

 private:
  std::shared_ptr<I2C> i2c_;
  uint8_t econ_base_;
  Compiler compiler_;
  std::string type_;
  std::map<uint16_t, size_t> econ_reg_nbytes_lut_;
  /// register -> bits of read-write parameters
  std::map<int, uint8_t> readback_masks_;
  mutable ::pflib::logging::logger the_log_{::pflib::logging::get("econ")};
};

}  // namespace pflib

#endif  // PFLIB_ECON_H_INCLUDED
