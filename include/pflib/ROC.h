#ifndef PFLIB_ROC_H_INCLUDED
#define PFLIB_ROC_H_INCLUDED

#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "pflib/Compile.h"
#include "pflib/I2C.h"
#include "pflib/TempParameters.h"
#include "pflib/logging/Logging.h"

namespace pflib {

/**
 * @class ROC setup
 */
class ROC {
  static const int N_REGISTERS_PER_PAGE = 32;

 public:
  ROC(std::shared_ptr<I2C> i2c, uint8_t roc_base_addr,
      const std::string& type_version);

  void setRunMode(bool active = true);
  bool isRunMode();
  const std::string& type() const;

  std::vector<uint8_t> readPage(int ipage, int len);
  void writePage(int ipage, std::vector<uint8_t> vals);
  uint8_t getValue(int page, int offset);
  void setValue(int page, int offset, uint8_t value);

  std::vector<std::string> getDirectAccessParameters();
  bool getDirectAccess(const std::string& name);
  bool getDirectAccess(int reg, int bit);
  void setDirectAccess(const std::string& name, bool val);
  void setDirectAccess(int reg, int bit, bool val);

  /**
   * set registers on the HGCROC to specific values
   *
   * @param[in] registers The input map has the page as the first key and the
   * register in the page as the second key and then the 8-bit register value.
   */
  void setRegisters(const std::map<int, std::map<int, uint8_t>>& registers);

  /**
   * get registers from the HGCROC
   *
   * @param[in] selected registers to get values for, all registers if empty
   * @return register values currently on the chip
   */
  std::map<int, std::map<int, uint8_t>> getRegisters(
      const std::map<int, std::map<int, uint8_t>>& selected = {});

  /**
   * Get the parameters for the input page
   *
   * @param[in] page name of page to get parameters for
   */
  std::map<std::string, uint64_t> getParameters(const std::string& page);

  /**
   * Retrieve all of the manual-documented defaults for all parameters
   *
   * The values are not very interesting (they are all zero in v3 chips),
   * but this can be helpful for looking through a parameter listing
   * organized by page.
   *
   * @return mapping of page->param->value
   */
  std::map<std::string, std::map<std::string, uint64_t>> defaults();

  /**
   * Apply the input parameter mapping onto the chip
   *
   * @param[in] parameters mapping of parameters to apply where the
   * first key is the page name, the second key is the parameter in
   * that page and the value is the parameter value
   * @return chip registers that **were** on the chip before the application
   * of these parameters, helpful if users want to unset them later with
   * TempParameters
   */
  std::map<int, std::map<int, uint8_t>> applyParameters(
      const std::map<std::string, std::map<std::string, uint64_t>>& parameters);

  /**
   * Load the input parameters onto the chip
   *
   * @param[in] file_path path to YAML file containing parameters to load
   * @param[in] prepend_defaults if true, use the default values for all
   * parameters before applying the YAML file itself, else only apply
   * the parameters contained in the YAML file
   */
  void loadParameters(const std::string& file_path, bool prepend_defaults);

  /**
   * Apply the parameters in a YAML node on top of the values on the chip
   *
   * The node is parsed like a YAML settings file (page name -> parameter
   * name -> value, case insensitive, wildcards allowed).
   *
   * @param[in] params YAML map of pages to parameters
   */
  void loadParameters(const YAML::Node& params);

  /**
   * Short-hand for applying a single parameter
   *
   * We construct a small std::map and use the applyParameters function above.
   *
   * @param[in] page name of page
   * @param[in] param name of parameter in that page
   * @param[in] val value to set parameter to
   */
  void applyParameter(const std::string& page, const std::string& param,
                      const uint64_t& val);

  /**
   * Dump the settings of the HGCROC into the input filepath
   *
   * @param[in] filepath file to which to dump settings into
   * @param[in] decompile if true, decompile the registers into parameters
   * and write a YAML file, else just write a CSV file of the registers
   * @param[in] use_csv if true (and decompile is false), write out the
   * registers into a CSV, otherwise write into IHEX for safety
   */
  void dumpSettings(const std::string& filepath, bool decompile, bool use_csv);

  /**
   * load the settings from the input filepath onto the HGCROC
   *
   * @param[in] filepath path to file that contains the registers
   * and their values to load (either in CSV or IHEX)
   * @param[in] is_csv flag to tell if the file is in CSV or IHEX format
   *
   * @see loadParameters if you want to load a YAML file of parameter values.
   * It is separate because it requires extra complexity to compile the
   * parameters into registers.
   */
  void loadSettings(const std::string& filepath, bool is_csv);

  /// page -> register -> {value on the chip, wanted value}
  using RegisterDiff =
      std::map<int, std::map<int, std::pair<uint8_t, uint8_t>>>;

  /**
   * Compare the chip with parameter settings applied in order
   *
   * The registers the settings touch are read, the settings are
   * compiled onto a copy and the registers that would change are
   * returned. Run state (RUNL/RUNR) and chip-driven status are skipped.
   * A register is reported only if a second read of its page differs too.
   *
   * @param[in] layers settings in the order they were applied, e.g.
   * base, per-ROC calibration, masks, overrides
   * @param[in] from_reset the layers were applied after a hard reset, so
   * every other configuration parameter must be at its default
   * @return registers that differ from the settings
   */
  RegisterDiff compareParameters(
      const std::vector<std::map<std::string, std::map<std::string, uint64_t>>>&
          layers,
      bool from_reset = false);

  /**
   * Compare the chip with a register image written by dumpSettings
   *
   * Only the bits of configuration parameters are compared, skipping
   * status, counters, run state and the write-only HALFWISE pages.
   * A register is reported only if a second read of its page differs too.
   *
   * @param[in] filepath IHEX image (ROC.DUMP_IMAGE)
   * @return registers that differ from the image
   */
  RegisterDiff compareImage(const std::string& filepath);

  /// write the wanted values of the registers that differ
  void repair(const RegisterDiff& diff);

  /// names of the parameters with any of bits in a register
  std::vector<std::string> describe(int page, int reg, uint8_t bits);

  /**
   * start a set of test parameters
   *
   * Use when you want to temporarily set parameters on the chip
   * which will then be re-set back to their previous values later.
   *
   * example
   * ```cpp
   * // PAGE.PARAM1 and PAGE.PARAM2 have some values from
   * // previous settings that were applied
   * {
   *   auto test_parameter_handle = roc.testParameters()
   *     .add("PAGE", "PARAM1", 42)
   *     .add("PAGE", "PARAM2", 32);
   *     .apply();
   *   // PAGE.PARAM1 == 42 and PAGE.PARAM2 == 32
   * }
   * // PAGE.PARAM1 restored to previous settings
   * ```
   */
  TempParameters<ROC>::Builder testParameters();

  /**
   * Set the I2C bus speed used for the transactions with this ROC
   *
   * @param[in] khz bus speed in kHz
   */
  void setBusSpeed(int khz);

  /// drive SCL of the bus to this ROC push-pull instead of open-drain
  void setSCLPushPull(bool push_pull);

  /**
   * Test the I2C bus to this ROC without retries
   *
   * Each try writes the register pointer, reads it back and reads the
   * registers behind it twice. Nothing in the configuration of the chip
   * is changed.
   *
   * @param[in] n_tries number of tries
   * @return number of tries with a failed transaction or a wrong readback
   */
  int countI2CErrors(int n_tries);

 private:
  /// set the register pointer (R0, R1) and read it back until it matches
  void setPointer(uint16_t addr);
  /// bits of a register that read back what was written
  uint8_t readbackMask(int page, int reg) const;
  /// forget R1 if n R3 transfers from addr carried it to the next value
  void autoIncremented(uint16_t addr, int n);
  /**
   * write consecutive registers with R3 in chunks, reading each back
   *
   * @param[in] page page number
   * @param[in] start first register
   * @param[in] vals register values from start on
   */
  void writeRun(int page, int start, const std::vector<uint8_t>& vals);
  /// R1 value of the last pointer set, -1 if unknown
  int r1_{-1};
  /**
   * Re-read the pages that differ and keep what differs in both reads
   *
   * @param[in] selected registers read for the comparison
   * @param[in] chip first read of the selected registers
   * @param[in] want_of wanted register values for a given chip read
   * @return registers that differ in both reads, with the second value
   */
  RegisterDiff confirmDiff(
      const std::map<int, std::map<int, uint8_t>>& selected,
      std::map<int, std::map<int, uint8_t>> chip,
      const std::function<std::map<int, std::map<int, uint8_t>>(
          const std::map<int, std::map<int, uint8_t>>&)>& want_of);
  std::shared_ptr<I2C> i2c_;
  uint8_t roc_base_;
  /// I2C bus speed in kHz
  int bus_khz_{1400};
  std::string type_version_;
  Compiler compiler_;
  /// page -> register -> bits of read-write parameters
  std::map<int, std::map<int, uint8_t>> readback_masks_;
  /// pages holding only write-only parameters (HALFWISE)
  std::set<int> write_only_pages_;
  mutable ::pflib::logging::logger the_log_{::pflib::logging::get("roc")};
};

}  // namespace pflib

#endif  // PFLIB_ROC_H_INCLUDED
