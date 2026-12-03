#include "pflib/ROC.h"

#include <unistd.h>
#include <yaml-cpp/yaml.h>

#include <fstream>
#include <iostream>
#include <set>

#include "pflib/packing/Hex.h"
#include "pflib/utility/intel_hex.h"
#include "pflib/utility/load_integer_csv.h"
#include "register_maps/direct_access.h"

class ByteVector {
  const std::vector<uint8_t>& v_;

 public:
  ByteVector(const std::vector<uint8_t>& v) : v_{v} {}
  friend inline std::ostream& operator<<(std::ostream& o,
                                         const ByteVector& self) {
    o << "[" << std::setfill('0') << std::hex;
    for (const auto& v : self.v_) {
      o << " " << std::setw(2) << static_cast<int>(v);
    }
    o << " ]" << std::setfill(' ') << std::dec;
    return o;
  }
};

namespace pflib {

ROC::ROC(std::shared_ptr<I2C> i2c, uint8_t roc_base_addr,
         const std::string& type_version)
    : i2c_{i2c},
      roc_base_{roc_base_addr},
      type_version_{type_version},
      compiler_{Compiler::get(type_version)} {
  readback_masks_ = compiler_.readback_masks();
  write_only_pages_ = compiler_.write_only_pages();
  pflib_log(debug) << "base addr " << packing::hex(roc_base_);
}

uint8_t ROC::readbackMask(int page, int reg) const {
  auto page_it = readback_masks_.find(page);
  if (page_it == readback_masks_.end()) return 0xff;
  auto reg_it = page_it->second.find(reg);
  // registers without parameters are checked in full
  return (reg_it == page_it->second.end()) ? 0xff : reg_it->second;
}

const std::string& ROC::type() const { return type_version_; }

void ROC::setBusSpeed(int khz) { bus_khz_ = khz; }

void ROC::setSCLPushPull(bool push_pull) { i2c_->set_scl_push_pull(push_pull); }

/// maximum number of times to attempt I2C transaction
static const int MAX_TRIES = 20;

/**
 * The limit on the number of bytes included in any single
 * I2C transaction (read or write). This is set by the LpGBT
 * I2C Master block.
 */
static const int MAX_NBYTES = 16;

/**
 * A misheard I2C address on a noisy bus sends the pointer bytes to another
 * sub-register, so the following read or write lands in the wrong place.
 * Read R0 and R1 back before trusting the pointer.
 *
 * Stray bytes on the chip equal the R1 value, so R1 is only written when
 * it changes: when the last pointer set had the same high byte and R1
 * still reads so.
 */
void ROC::setPointer(uint16_t addr) {
  uint8_t high = (addr >> 8) & 0xff;
  for (int i_try{0}; i_try < MAX_TRIES; i_try++) {
    // unknown until the readback matches, also if a transaction throws
    int known = r1_;
    r1_ = -1;
    i2c_->write_byte(roc_base_ + 0, addr & 0xff);
    bool keep = (known == high) and i2c_->read_byte(roc_base_ + 1) == high;
    if (not keep) i2c_->write_byte(roc_base_ + 1, high);
    uint16_t got = i2c_->read_byte(roc_base_ + 0) |
                   (uint16_t(i2c_->read_byte(roc_base_ + 1)) << 8);
    if (got == addr) {
      r1_ = high;
      return;
    }
    pflib_log(warn) << "I2C pointer readback " << pflib::packing::hex(got)
                    << " != " << pflib::packing::hex(addr);
  }
  PFEXCEPTION_RAISE("I2CPointer", "Failed to set the ROC register pointer");
}

void ROC::autoIncremented(uint16_t addr, int n) {
  // R3 moved R1 on
  if (((addr + n) >> 8) != (addr >> 8)) r1_ = -1;
}

int ROC::countI2CErrors(int n_tries) {
  // register addresses with different bit patterns
  static const uint16_t ADDRS[] = {0x0155, 0x02aa, 0x0533, 0x0acc,
                                   0x0b0f, 0x04f0, 0x03e1, 0x0a55};
  static const int N_READ = 8;
  i2c_->set_bus_speed(bus_khz_);
  int errors{0};
  for (int i_try{0}; i_try < n_tries; i_try++) {
    uint16_t addr = ADDRS[i_try % 8];
    try {
      std::vector<uint8_t> chunks[2];
      bool pointer_ok{true};
      // R3 moves the pointer on, so set it before each read
      for (auto& chunk : chunks) {
        i2c_->write_byte(roc_base_ + 0, addr & 0xff);
        i2c_->write_byte(roc_base_ + 1, (addr >> 8) & 0xff);
        uint16_t got = i2c_->read_byte(roc_base_ + 0) |
                       (uint16_t(i2c_->read_byte(roc_base_ + 1)) << 8);
        if (got != addr) pointer_ok = false;
        chunk = i2c_->general_write_read(roc_base_ + 3, {}, N_READ);
      }
      if (not pointer_ok or chunks[0] != chunks[1]) errors++;
    } catch (const pflib::Exception&) {
      errors++;
    }
  }
  r1_ = -1;
  return errors;
}

std::vector<uint8_t> ROC::readPage(int ipage, int len) {
  i2c_->set_bus_speed(bus_khz_);

  /**
   * The HGCROC itself supports a variant of multi-byte transactions
   * where the address auto-increments when the byte transaction
   * (write or read) is done on R3 instead of R2.
   */

  uint16_t page_base_addr = (ipage << 5);
  pflib_log(debug) << "reading " << len << " bytes from "
                   << pflib::packing::hex(page_base_addr);

  int n_bytes_left = len;
  std::vector<uint8_t> data;
  data.reserve(len);
  bool pointer_ok{false};
  do {
    int n_read = (n_bytes_left < MAX_NBYTES) ? n_bytes_left : MAX_NBYTES;
    int i_try{0};
    bool done{false};
    do {
      try {
        // R3 auto-increments, after a good chunk the pointer is already here
        // v3c HGCROCs fix the I2C instability, with only v3c drop setPointer
        uint16_t addr = page_base_addr + (len - n_bytes_left);
        if (not pointer_ok) setPointer(addr);
        auto chunk = i2c_->general_write_read(roc_base_ + 3, {}, n_read);
        autoIncremented(addr, n_read);
        // read twice, a corrupted transfer rarely repeats
        setPointer(addr);
        auto again = i2c_->general_write_read(roc_base_ + 3, {}, n_read);
        autoIncremented(addr, n_read);
        if (again != chunk) {
          PFEXCEPTION_RAISE("I2CReadMismatch",
                            "two reads of the same chunk differ");
        }
        pflib_log(debug) << "got " << chunk.size()
                         << " bytes: " << ByteVector(chunk);
        data.insert(data.end(), chunk.begin(), chunk.end());
        done = true;
        pointer_ok = true;
      } catch (const pflib::Exception& e) {
        pointer_ok = false;
        i_try++;
        usleep(1000 * i_try);
        pflib_log(warn) << "I2C attempt " << i_try << " reading page " << ipage
                        << " failed with [" << e.name() << "]: " << e.message();
      }
    } while (not done and i_try < MAX_TRIES);

    if (not done) {
      PFEXCEPTION_RAISE("I2CFail", "Failed to readPage after " +
                                       std::to_string(MAX_TRIES) + " attempts");
    }

    n_bytes_left -= n_read;
  } while (n_bytes_left > 0);
  pflib_log(debug) << ByteVector(data);
  return data;
}

void ROC::writePage(int ipage, std::vector<uint8_t> vals) {
  writeRun(ipage, 0, vals);
}

void ROC::writeRun(int ipage, int start, const std::vector<uint8_t>& vals) {
  i2c_->set_bus_speed(bus_khz_);

  /**
   * The HGCROC itself supports a variant of multi-byte transactions
   * where the address auto-increments when the byte transaction
   * (write or read) is done on R3 instead of R2.
   */

  uint16_t page_base_addr = (ipage << 5) + start;

  auto start_byte = vals.begin();
  bool pointer_ok{false};
  do {
    int n_bytes_left = vals.end() - start_byte;
    int n_read = (n_bytes_left < MAX_NBYTES) ? n_bytes_left : MAX_NBYTES;
    std::vector<uint8_t> chunk(start_byte, start_byte + n_read);
    int i_try{0};
    bool done{false};
    do {
      try {
        // R3 auto-increments, after a good chunk the pointer is already here
        // v3c HGCROCs fix the I2C instability, with only v3c drop setPointer
        uint16_t addr = page_base_addr + (start_byte - vals.begin());
        if (not pointer_ok) setPointer(addr);
        i2c_->general_write_read(roc_base_ + 3, chunk, 0);
        autoIncremented(addr, chunk.size());
        // read back what landed
        setPointer(addr);
        auto got = i2c_->general_write_read(roc_base_ + 3, {}, chunk.size());
        autoIncremented(addr, chunk.size());
        // only read-write bits read back what was written
        bool differs = (got.size() != chunk.size());
        for (size_t i{0}; not differs and i < chunk.size(); i++) {
          int reg = (addr & 0x1f) + i;
          differs = ((got[i] ^ chunk[i]) & readbackMask(ipage, reg)) != 0;
        }
        if (differs) {
          PFEXCEPTION_RAISE("I2CWriteMismatch",
                            "chunk read back differs from what was written");
        }
        done = true;
        pointer_ok = true;
      } catch (const pflib::Exception& e) {
        pointer_ok = false;
        i_try++;
        usleep(1000 * i_try);
        pflib_log(warn) << "I2C attempt " << i_try << " writing page " << ipage
                        << " failed with [" << e.name() << "]: " << e.message();
      }
    } while (not done and i_try < MAX_TRIES);

    if (not done) {
      PFEXCEPTION_RAISE("I2CFail", "Failed to writePage after " +
                                       std::to_string(MAX_TRIES) + " attempts");
    }

    start_byte += n_read;
  } while (start_byte != vals.end());
}

uint8_t ROC::getValue(int ipage, int offset) {
  i2c_->set_bus_speed(bus_khz_);

  // set the address
  uint16_t fulladdr = (ipage << 5) | offset;
  pflib_log(debug) << "ROC::getValue(" << ipage << ", " << offset
                   << ") -> full addr " << fulladdr;

  for (int i_try{0}; i_try < MAX_TRIES; i_try++) {
    try {
      setPointer(fulladdr);
      // R2 does not auto-increment: read twice
      uint8_t val = i2c_->read_byte(roc_base_ + 2);
      if (i2c_->read_byte(roc_base_ + 2) != val) {
        PFEXCEPTION_RAISE("I2CReadMismatch",
                          "two reads of one register differ");
      }
      return val;
    } catch (const pflib::Exception& e) {
      pflib_log(warn) << "I2C attempt " << i_try << " on addr " << fulladdr
                      << " failed with [" << e.name() << "]: " << e.message();
    }
  }

  PFEXCEPTION_RAISE("I2CFail", "Failed to getValue after " +
                                   std::to_string(MAX_TRIES) + " attempts");
}

std::vector<std::string> ROC::getDirectAccessParameters() {
  std::vector<std::string> names;
  names.reserve(pflib::DIRECT_ACCESS_PARAMETER_LUT.size());
  for (const auto& [name, spec] : pflib::DIRECT_ACCESS_PARAMETER_LUT) {
    names.push_back(name);
  }
  return names;
}

bool ROC::getDirectAccess(const std::string& name) {
  auto spec_it = pflib::DIRECT_ACCESS_PARAMETER_LUT.find(name);
  if (spec_it == pflib::DIRECT_ACCESS_PARAMETER_LUT.end()) {
    PFEXCEPTION_RAISE("BadName", "Direct Access parameter named '" + name +
                                     "' not found in mapping.");
  }
  return getDirectAccess(spec_it->second.reg, spec_it->second.bit_location);
}

bool ROC::getDirectAccess(int reg, int bit) {
  if (reg < 4 or reg > 7) {
    PFEXCEPTION_RAISE("BadReg",
                      "Direct access registers are the values 4, 5, 6, and 7.");
  }
  if (bit < 0 or bit > 7) {
    PFEXCEPTION_RAISE(
        "BadBit", "Direct access bit locations are the indices from 0 to 7.");
  }
  uint8_t reg_val = i2c_->read_byte(roc_base_ + reg);
  return ((reg_val >> bit) & 0b1) == 1;
}

void ROC::setDirectAccess(const std::string& name, bool val) {
  auto spec_it = pflib::DIRECT_ACCESS_PARAMETER_LUT.find(name);
  if (spec_it == pflib::DIRECT_ACCESS_PARAMETER_LUT.end()) {
    PFEXCEPTION_RAISE("BadName", "Direct Access parameter named '" + name +
                                     "' not found in mapping.");
  }
  setDirectAccess(spec_it->second.reg, spec_it->second.bit_location, val);
}

void ROC::setDirectAccess(int reg, int bit, bool val) {
  if (reg < 4 or reg > 7) {
    PFEXCEPTION_RAISE("BadReg",
                      "Direct access registers are the values 4, 5, 6, and 7.");
  }
  if (reg == 7) {
    PFEXCEPTION_RAISE("BadReg", "Direct access register 7 is read only.");
  }
  if (bit < 0 or bit > 7) {
    PFEXCEPTION_RAISE(
        "BadBit", "Direct access bit locations are the indices from 0 to 7.");
  }
  // get the register
  uint8_t reg_val = i2c_->read_byte(roc_base_ + reg);
  // clear the value in that bit position
  reg_val &= ~(static_cast<uint8_t>(1) << bit);
  // set the bit to the same as our value
  reg_val |= (static_cast<uint8_t>(val ? 1 : 0) << bit);
  // write the register back
  i2c_->write_byte(roc_base_ + reg, reg_val);
}

static const int TOP_PAGE = 45;
static const int MASK_RUN_MODE = 0x3;

void ROC::setRunMode(bool active) {
  uint8_t cval = getValue(TOP_PAGE, 0);
  uint8_t imask = 0xFF ^ MASK_RUN_MODE;
  cval &= imask;
  if (active) cval |= MASK_RUN_MODE;
  setValue(TOP_PAGE, 0, cval);
}

bool ROC::isRunMode() {
  uint8_t cval = getValue(TOP_PAGE, 0);
  return cval & MASK_RUN_MODE;
}

void ROC::setValue(int page, int offset, uint8_t value) {
  i2c_->set_bus_speed(bus_khz_);
  uint16_t fulladdr = (page << 5) | offset;
  // read-only and write-only bits do not read back what was written
  uint8_t mask = readbackMask(page, offset);

  for (int i_try{0}; i_try < MAX_TRIES; i_try++) {
    try {
      setPointer(fulladdr);
      i2c_->write_byte(roc_base_ + 2, value & 0xFF);
      if (mask != 0 and ((i2c_->read_byte(roc_base_ + 2) ^ value) & mask)) {
        PFEXCEPTION_RAISE("I2CWriteMismatch", "register read back differs");
      }
      // leave to signal we don't need to try anymore
      return;
    } catch (const pflib::Exception& e) {
      pflib_log(warn) << "I2C attempt " << i_try << " on addr " << fulladdr
                      << " failed with [" << e.name() << "]: " << e.message();
    }
  }

  PFEXCEPTION_RAISE("I2CFail", "Failed to ROC::setValue after " +
                                   std::to_string(MAX_TRIES) + " attempts");
}

void ROC::setRegisters(const std::map<int, std::map<int, uint8_t>>& registers) {
  // consecutive registers go in R3 chunks, about 10x fewer transactions
  for (const auto& [page, regs] : registers) {
    auto it = regs.begin();
    while (it != regs.end()) {
      int start = it->first;
      std::vector<uint8_t> run;
      while (it != regs.end() and it->first == start + int(run.size())) {
        run.push_back(it->second);
        ++it;
      }
      if (run.size() == 1) {
        setValue(page, start, run[0]);
      } else {
        writeRun(page, start, run);
      }
    }
  }
}

std::map<int, std::map<int, uint8_t>> ROC::getRegisters(
    const std::map<int, std::map<int, uint8_t>>& selected) {
  std::map<int, std::map<int, uint8_t>> chip_reg;
  if (selected.empty()) {
    /**
     * When the input map is empty, then read all registers.
     */
    for (int page : compiler_.get_known_pages()) {
      if (write_only_pages_.count(page)) continue;
      std::vector<uint8_t> v = readPage(page, N_REGISTERS_PER_PAGE);
      for (int reg{0}; reg < N_REGISTERS_PER_PAGE; reg++) {
        chip_reg[page][reg] = v.at(reg);
      }
    }
  } else {
    /**
     * When the input map is not empty, only read the registers that are within
     * that mapping.
     */
    for (auto& page : selected) {
      int page_id = page.first;
      if (page.second.empty()) continue;
      // stop after the last selected register, channel pages fit in one chunk
      int len = page.second.rbegin()->first + 1;
      if (len > N_REGISTERS_PER_PAGE) len = N_REGISTERS_PER_PAGE;
      std::vector<uint8_t> on_chip_reg_values = readPage(page_id, len);
      for (int i{0}; i < len; i++) {
        // skip un-touched registers
        if (page.second.find(i) == page.second.end()) continue;
        chip_reg[page_id][i] = on_chip_reg_values.at(i);
      }
    }
  }
  return chip_reg;
}

void ROC::loadSettings(const std::string& file_name, bool is_csv) {
  if (is_csv) {
    /**
     * @note When loading from CSV, we do not assume that all of the registers
     * are present and therefore we do single-byte I2C transactions for
     * everything.
     */
    utility::load_integer_csv(file_name, [this](const std::vector<int>& cells) {
      if (cells.size() == 3) {
        setValue(cells.at(0), cells.at(1), cells.at(2));
      } else {
        pflib_log(warn) << "Ignoring ROC CSV register settings line without "
                           "exactly three columns";
      }
    });
  } else {
    utility::intel_hex::Reader r{file_name};
    while (r.next()) {
      auto d = r.get();
      writePage(d.addr(), d.get_bytes());
    }
  }
}

std::map<std::string, uint64_t> ROC::getParameters(const std::string& page) {
  /**
   * get registers corresponding to a page
   */
  std::string PAGE{upper_cp(page)};
  auto registers = compiler_.getRegisters(PAGE);

  /**
   * Get the values of these registers from the chip
   */
  auto chip_reg = getRegisters(registers);

  /**
   * De-compile the registers back into the parameter mapping
   *
   * We don't be careful here since we are skipping pages
   */
  auto chip_params = compiler_.decompile(chip_reg, false);

  return chip_params[PAGE];
}

std::map<std::string, std::map<std::string, uint64_t>> ROC::defaults() {
  return compiler_.defaults();
}

using Settings = std::map<std::string, std::map<std::string, uint64_t>>;
using Registers = std::map<int, std::map<int, uint8_t>>;

/**
 * Re-map the HALFWISE parameters to their corresponding channels so that
 * the "touched" registers are the CH_## ones instead of the write-only
 * HALFWISE_# ones
 *
 * @note Copying the HALFWISE_# parameters into the constituent CH_##
 * parameters will increasing compile and load times since it multiples the
 * number of registers we need to read/write by a factor of 36.
 */
static Settings expand_halfwise(const Settings& parameters) {
  auto affected_parameters = parameters;
  for (int half{0}; half < 2; half++) {
    std::string halfwise = "HALFWISE_" + std::to_string(half);
    if (auto page_it = affected_parameters.find(halfwise);
        page_it != affected_parameters.end()) {
      int ch_0 = (half == 0) ? 0 : 36;
      for (int i_ch{0}; i_ch < 36; i_ch++) {
        std::string ch_page = "CH_" + std::to_string(i_ch + ch_0);
        affected_parameters[ch_page] = page_it->second;
      }
      affected_parameters.erase(affected_parameters.find(halfwise));
    }
  }
  return affected_parameters;
}

std::map<int, std::map<int, uint8_t>> ROC::applyParameters(
    const std::map<std::string, std::map<std::string, uint64_t>>&
        all_parameters) {
  auto parameters = compiler_.drop_read_only(all_parameters);
  /**
   * Step 1. get registers YAML file contains by compiling without defaults
   *    - HALFWISE parameters are mapped onto their channels
   */
  auto touched_registers = compiler_.compile(expand_halfwise(parameters));
  /**
   * Step 2. get the current register values on the chip for the registers that
   * are affected
   */
  auto chip_reg{getRegisters(touched_registers)};
  // copy of current chip values to return
  auto ret_val = chip_reg;
  /**
   * Step 3. compile this parameter onto those register values
   *    we can use the lower-level compile here because the
   *    compile in step 1 checks that all of the page and param
   *    names are correct
   */
  for (auto& page : parameters) {
    std::string page_name = upper_cp(page.first);
    for (auto& param : page.second) {
      compiler_.compile(page_name, upper_cp(param.first), param.second,
                        chip_reg);
    }
  }
  /**
   * Step 4. put these updated values onto the chip
   */
  this->setRegisters(chip_reg);
  return ret_val;
}

void ROC::loadParameters(const std::string& file_path, bool prepend_defaults) {
  if (prepend_defaults) {
    /**
     * If we prepend defaults, then ALL of the parameters will be
     * touched and so we do need to bother reading the current
     * values and overlaying the new ones, instead we jump straight
     * to setting the registers.
     */
    auto settings = compiler_.compile(file_path, true);
    setRegisters(settings);
  } else {
    /**
     * If we don't prepend the defaults, then we use the other applyParameters
     * function to overlay the parameters we passed on top of the ones currently
     * on the chip after extracting them from the YAML file.
     */
    std::map<std::string, std::map<std::string, uint64_t>> parameters;
    compiler_.extract(std::vector<std::string>{file_path}, parameters);
    applyParameters(parameters);
  }
}

void ROC::loadParameters(const YAML::Node& params) {
  std::map<std::string, std::map<std::string, uint64_t>> parameters;
  compiler_.extract(params, parameters);
  applyParameters(parameters);
}

void ROC::applyParameter(const std::string& page, const std::string& param,
                         const uint64_t& val) {
  std::map<std::string, std::map<std::string, uint64_t>> p;
  p[page][param] = val;
  this->applyParameters(p);
}

void ROC::dumpSettings(const std::string& filename, bool should_decompile,
                       bool use_csv) {
  if (filename.empty()) {
    PFEXCEPTION_RAISE("Filename", "No filename provided to dump roc settings.");
  }
  std::ofstream f{filename};
  if (not f.is_open()) {
    PFEXCEPTION_RAISE(
        "File", "Unable to open file " + filename + " in dump roc settings.");
  }

  if (should_decompile) {
    // read all the pages and store them in memory
    std::map<int, std::map<int, uint8_t>> register_values{getRegisters({})};

    /**
     * decompile while being careful since we knowingly are attempting
     * to read ALL of the parameters on the chip
     */
    std::map<std::string, std::map<std::string, uint64_t>> parameter_values =
        compiler_.decompile(register_values, true);

    YAML::Emitter out;
    out << YAML::BeginMap;
    for (const auto& page : parameter_values) {
      out << YAML::Key << page.first;
      out << YAML::Value << YAML::BeginMap;
      for (const auto& param : page.second) {
        out << YAML::Key << param.first << YAML::Value << param.second;
      }
      out << YAML::EndMap;
    }
    out << YAML::EndMap;

    f << out.c_str();
  } else {
    // read all the pages and write to CSV/IHEX while reading
    pflib::utility::intel_hex::Writer w{filename};
    pflib::utility::intel_hex::DataRecord d;
    for (int page : compiler_.get_known_pages()) {
      // reads of write-only pages (HALFWISE) do not return what was written
      if (write_only_pages_.count(page)) continue;
      std::vector<uint8_t> v = readPage(page, N_REGISTERS_PER_PAGE);
      if (use_csv) {
        for (int reg{0}; reg < N_REGISTERS_PER_PAGE; reg++) {
          f << page << "," << reg << "," << packing::hex(v.at(reg)) << '\n';
        }
      } else {
        d.from_bytes(page, v);
        w.add(d);
      }
    }
  }

  f.flush();
}

/**
 * Run state and chip-driven status, not configuration
 *
 * PLL_LOCKED_SC follows the PLL, the others are read-only status and
 * counters (see the HGCROC3 manual, Top sub-block registers 8-20).
 */
static const std::set<std::pair<std::string, std::string>> NOT_CONFIG = {
    {"TOP", "RUNL"},       {"TOP", "RUNR"},       {"TOP", "PLL_LOCKED_SC"},
    {"TOP", "B_OUT"},      {"TOP", "SROUT"},      {"TOP", "STATUSL"},
    {"TOP", "STATUSR"},    {"TOP", "LOCK_COUNT"}, {"TOP", "FC_ERROR_COUNT"},
    {"TOP", "ERR_COUNTL"}, {"TOP", "ERR_COUNTR"}};

static Settings config_only(const Settings& settings) {
  Settings kept;
  for (const auto& [page, params] : settings) {
    std::string PAGE{upper_cp(page)};
    for (const auto& [param, val] : params) {
      std::string PARAM{upper_cp(param)};
      if (NOT_CONFIG.count({PAGE, PARAM})) continue;
      kept[PAGE][PARAM] = val;
    }
  }
  return kept;
}

/// defaults of every writable parameter except HALFWISE and state
static Settings config_defaults(Compiler& compiler) {
  Settings params = config_only(compiler.defaults());
  for (auto it = params.begin(); it != params.end();) {
    if (it->first.starts_with("HALFWISE_")) {
      it = params.erase(it);
    } else {
      ++it;
    }
  }
  return params;
}

static ROC::RegisterDiff compare_registers(
    const Registers& chip, const Registers& want,
    const std::function<uint8_t(int, int)>& mask_of) {
  ROC::RegisterDiff diff;
  for (const auto& [page, regs] : want) {
    for (const auto& [reg, val] : regs) {
      uint8_t got = chip.at(page).at(reg);
      // read-only and write-only bits are not configuration
      uint8_t m = mask_of(page, reg);
      if ((got ^ val) & m) {
        diff[page][reg] = {got, uint8_t((got & ~m) | (val & m))};
      }
    }
  }
  return diff;
}

ROC::RegisterDiff ROC::compareParameters(const std::vector<Settings>& layers,
                                         bool from_reset) {
  // after a hard reset every parameter starts at its default
  std::vector<Settings> expanded;
  if (from_reset) expanded.push_back(config_defaults(compiler_));
  for (const auto& layer : layers) {
    expanded.push_back(config_only(expand_halfwise(layer)));
  }
  // registers touched by any layer
  Registers touched;
  for (const auto& layer : expanded) {
    for (const auto& [page, regs] : compiler_.compile(layer)) {
      for (const auto& [reg, val] : regs) touched[page][reg] = 0;
    }
  }
  // an empty selection would read the whole chip
  if (touched.empty()) return {};

  return confirmDiff(touched, getRegisters(touched),
                     [&](const Registers& chip) {
                       auto want = chip;
                       for (const auto& layer : expanded) {
                         for (const auto& [page, params] : layer) {
                           for (const auto& [param, val] : params) {
                             compiler_.compile(page, param, val, want);
                           }
                         }
                       }
                       return want;
                     });
}

ROC::RegisterDiff ROC::compareImage(const std::string& filepath) {
  Registers image;
  utility::intel_hex::Reader r{filepath};
  while (r.next()) {
    const auto& d = r.get();
    const auto& bytes = d.get_bytes();
    for (int reg{0}; reg < int(bytes.size()); reg++) {
      image[d.addr()][reg] = bytes.at(reg);
    }
  }

  auto mask = compiler_.mask(config_defaults(compiler_));

  Registers selected;
  for (const auto& [page, regs] : mask) {
    auto page_it = image.find(page);
    if (page_it == image.end()) continue;
    for (const auto& [reg, bits] : regs) {
      if (bits != 0 and page_it->second.count(reg)) selected[page][reg] = 0;
    }
  }
  if (selected.empty()) {
    PFEXCEPTION_RAISE("BadImage", filepath + " has no configuration registers");
  }

  return confirmDiff(
      selected, getRegisters(selected), [&](const Registers& chip) {
        auto want = chip;
        for (auto& [page, regs] : want) {
          for (auto& [reg, val] : regs) {
            uint8_t bits = mask.at(page).at(reg);
            val = (val & ~bits) | (image.at(page).at(reg) & bits);
          }
        }
        return want;
      });
}

ROC::RegisterDiff ROC::confirmDiff(
    const Registers& selected, Registers chip,
    const std::function<Registers(const Registers&)>& want_of) {
  auto mask_of = [this](int page, int reg) { return readbackMask(page, reg); };
  auto first = compare_registers(chip, want_of(chip), mask_of);
  if (first.empty()) return first;
  // a bad read can repeat within one readPage, so read the pages again
  Registers again;
  for (const auto& [page, regs] : first) again[page] = selected.at(page);
  for (const auto& [page, regs] : getRegisters(again)) {
    for (const auto& [reg, val] : regs) chip[page][reg] = val;
  }
  auto second = compare_registers(chip, want_of(chip), mask_of);
  RegisterDiff confirmed;
  for (const auto& [page, regs] : first) {
    for (const auto& [reg, vals] : regs) {
      auto page_it = second.find(page);
      if (page_it != second.end() and page_it->second.count(reg)) {
        confirmed[page][reg] = page_it->second.at(reg);
      } else {
        pflib_log(warn) << "page " << page << " reg " << reg << ": read 0x"
                        << std::hex << int(vals.first) << ", re-read matches"
                        << std::dec;
      }
    }
  }
  return confirmed;
}

void ROC::repair(const RegisterDiff& diff) {
  Registers want;
  for (const auto& [page, regs] : diff) {
    for (const auto& [reg, vals] : regs) want[page][reg] = vals.second;
  }
  setRegisters(want);
}

std::vector<std::string> ROC::describe(int page, int reg, uint8_t bits) {
  return compiler_.describe(page, reg, bits);
}

TempParameters<ROC>::Builder ROC::testParameters() {
  return TempParameters<ROC>::Builder(*this);
}

}  // namespace pflib
