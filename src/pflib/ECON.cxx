#include "pflib/ECON.h"

#include <yaml-cpp/yaml.h>

#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

#include "pflib/packing/Hex.h"
#include "pflib/utility/load_integer_csv.h"

namespace pflib {

ECON::ECON(std::shared_ptr<I2C> i2c, uint8_t econ_base_addr,
           const std::string& type_version)
    : i2c_{i2c},
      econ_base_{econ_base_addr},
      compiler_{Compiler::get(type_version)},
      type_{type_version} {
  econ_reg_nbytes_lut_ = compiler_.build_register_byte_lut();
  // all ECON registers are on page 0
  readback_masks_ = compiler_.readback_masks()[0];

  pflib_log(debug) << "ECON base addr " << packing::hex(econ_base_);
}

uint32_t getParam(const std::vector<uint8_t>& data, size_t shift,
                  uint32_t mask) {
  // combine bytes into a little-endian integer
  // data[0] is the least significant byte, etc
  uint64_t value = 0;
  for (size_t i = 0; i < data.size(); ++i) {
    value |= (static_cast<uint64_t>(data[i]) << (8 * i));
  }

  // now extract the field
  return (value >> shift) & mask;
}

std::vector<uint8_t> newParam(std::vector<uint8_t> prev_value,
                              uint16_t reg_addr, int nbytes, uint32_t mask,
                              int shift, uint32_t value) {
  // combine bytes into a single integer
  uint32_t reg_val = 0;
  for (int i = 0; i < nbytes; ++i) {
    reg_val |= static_cast<uint32_t>(prev_value[i]) << (8 * i);
  }

  reg_val &= ~(mask << shift);
  reg_val |= ((value & mask) << shift);

  // split back into bytes
  std::vector<uint8_t> new_data;
  for (int i = 0; i < nbytes; ++i) {
    new_data.push_back(static_cast<uint8_t>((reg_val >> (8 * i)) & 0xFF));
  }

  // printf("To update register 0x%04x: bits [%d:%d] set to 0x%x\n",
  // reg_addr, shift + static_cast<int>(log2(mask)), shift, reg_val);

  return new_data;
}

static const uint64_t ADDR_RUNBIT = 0x03C5;
static const uint32_t MASK_RUNBIT = 1;
static const int SHIFT_RUNBIT = 23;
static const int NBYTES_RUNBIT = 3;

static const uint64_t ADDR_PUSMSTATE = 0x3DF;
static const uint32_t MASK_PUSMSTATE = 15;
static const int SHIFT_PUSMSTATE = 0;
static const int NBYTES_PUSMSTATE = 4;

static const uint64_t ADDR_FCMDSTATUS = 0x03AB;
static const int NBYTES_FCMDSTATUS = 1;

static const uint64_t ADDR_FCMD = 0x03A7;
static const int NBYTES_FCMD = 1;
static const int SHIFT_FCMDEDGE = 0;
static const uint32_t MASK_FCMDEDGE = 1;
static const int SHIFT_FCMDINVERT = 3;
static const uint32_t MASK_FCMDINVERT = 1;

void ECON::setRunMode(bool active, int edgesel, int fcmd_invert) {
  if (active) {
    // FC settings first: the PUSM starts the PLL lock with the run bit and
    // on the HCal backplane the PLL only locks with the HCal FC settings
    if (edgesel >= 0 && fcmd_invert >= 0) {
      pflib_log(debug) << "setting edge_sel = " << edgesel
                       << " and fcmd_invert = " << fcmd_invert;
      // set EdgeSel to 0
      std::vector<uint8_t> FCMDEDGE_read = getValues(ADDR_FCMD, NBYTES_FCMD);
      std::vector<uint8_t> FCMDEDGE_edgesel =
          newParam(FCMDEDGE_read, ADDR_FCMD, NBYTES_FCMD, MASK_FCMDEDGE,
                   SHIFT_FCMDEDGE, edgesel);
      // invert FCMD data to 1 (the ECON CM needs this)
      std::vector<uint8_t> FCMD_invert =
          newParam(FCMDEDGE_edgesel, ADDR_FCMD, NBYTES_FCMD, MASK_FCMDINVERT,
                   SHIFT_FCMDINVERT, fcmd_invert);
      setValues(ADDR_FCMD, FCMD_invert);
    }

    pflib_log(debug) << "asserting the run bit on the ECON";
    // set run bit to 1
    std::vector<uint8_t> RUNBIT_read = getValues(ADDR_RUNBIT, NBYTES_RUNBIT);
    std::vector<uint8_t> RUNBIT_one = newParam(
        RUNBIT_read, ADDR_RUNBIT, NBYTES_RUNBIT, MASK_RUNBIT, SHIFT_RUNBIT, 1);
    setValues(ADDR_RUNBIT, RUNBIT_one);
  }
}

int ECON::getPUSMRunValue() {
  return getParam(getValues(ADDR_RUNBIT, NBYTES_RUNBIT), SHIFT_RUNBIT,
                  MASK_RUNBIT);
}

int ECON::getPUSMStateValue() {
  return getParam(getValues(ADDR_PUSMSTATE, NBYTES_PUSMSTATE), SHIFT_PUSMSTATE,
                  MASK_PUSMSTATE);
}

bool ECON::isRunMode() {
  return getPUSMRunValue() == 1 && getPUSMStateValue() == 8;
}

std::vector<uint8_t> ECON::getValues(int reg_addr, int nbytes) {
  if (nbytes < 1) {
    pflib_log(error) << "Invalid nbytes = " << nbytes;
    return {};
  }

  std::vector<uint8_t> waddr;
  waddr.push_back(static_cast<uint8_t>((reg_addr >> 8) & 0xFF));
  waddr.push_back(static_cast<uint8_t>(reg_addr & 0xFF));
  std::vector<uint8_t> data =
      i2c_->general_write_read(econ_base_, waddr, nbytes);

  /*
  std::cout << "ECON::getValues(" << packing::hex(reg_addr)
            << ", " << nbytes << ") -> [";
  for (size_t i = 0; i < data.size(); ++i) {
    if (i > 0) std::cout << " ";
    std::cout << std::hex << std::setw(2) << std::setfill('0')
              << static_cast<int>(data[i]);
  }
  std::cout << "]\n";
   */

  return data;
}

void ECON::setValue(int reg_addr, uint64_t value, int nbytes) {
  if (nbytes <= 0 || nbytes > 8) {
    pflib_log(error) << "ECON::setValue called with invalid nbytes = "
                     << nbytes;
    return;
  }

  // split the value into bytes (little endian)
  std::vector<uint8_t> data;
  for (int i = 0; i < nbytes; ++i) {
    data.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFF));
  }

  setValues(reg_addr, data);
}

void ECON::setValues(int reg_addr, const std::vector<uint8_t>& values) {
  if (values.empty()) {
    pflib_log(error) << "ECON::setValues called with empty data vector";
    return;
  }

  /*
  std::ostringstream oss;
  oss << "ECON::setValues(" << packing::hex(reg_addr)
      << ", nbytes = " << values.size() << ") -> [";
  for (size_t i = 0; i < values.size(); ++i) {
    if (i > 0) oss << " ";
    oss << std::hex << std::setw(2) << std::setfill('0')
        << static_cast<int>(values[i]);
  }
  oss << "]";
  pflib_log(error) << oss.str();
  */

  // write buffer
  std::vector<uint8_t> wbuf;
  wbuf.push_back(static_cast<uint8_t>((reg_addr >> 8) & 0xFF));
  wbuf.push_back(static_cast<uint8_t>(reg_addr & 0xFF));
  wbuf.insert(wbuf.end(), values.begin(), values.end());

  // perform write, then read back (a garbled I2C transfer can land elsewhere)
  i2c_->general_write_read(econ_base_, wbuf, values.size());

  // compare only the bits of read-write parameters: write-only bits
  // (strobes, resets) read back 0 and read-only bits are set by the chip
  std::vector<uint8_t> check(values.size(), 0xff);
  bool any_check{false};
  for (size_t i = 0; i < values.size(); ++i) {
    auto it = readback_masks_.find(reg_addr + int(i));
    if (it != readback_masks_.end()) check[i] = it->second;
    any_check = any_check or check[i] != 0;
  }
  if (not any_check) return;

  std::ostringstream oss;
  for (int attempt = 0; attempt < 2; attempt++) {
    std::vector<uint8_t> back = getValues(reg_addr, values.size());
    oss.str("");
    for (size_t i = 0; i < values.size(); ++i) {
      if (check[i] == 0) continue;
      if (back.size() > i and ((back[i] ^ values[i]) & check[i]) == 0) continue;
      oss << std::hex << " [0x" << (reg_addr + int(i)) << "] wrote 0x"
          << int(values[i]) << " read ";
      if (back.size() > i) {
        oss << "0x" << int(back[i]);
      } else {
        oss << "none";
      }
    }
    if (oss.str().empty()) return;
    pflib_log(warn) << "ECON readback mismatch (attempt " << attempt
                    << "):" << oss.str();
    if (attempt == 0) i2c_->general_write_read(econ_base_, wbuf, values.size());
  }
  PFEXCEPTION_RAISE("ECONWriteMismatch",
                    "ECON register write did not read back:" + oss.str());
}

void ECON::setRegisters(
    const std::map<int, std::map<int, uint8_t>>& registers) {
  // registers[0] holds the actual register map
  const auto& reg_map = registers.at(0);

  // print every register addr and value pair
  // for (const auto& [reg_addr, value] : reg_map) {
  //  printf("setValue(0x%04x, 0x%02x)\n", reg_addr, value);
  //}

  // combine adjacent register locations into one write
  std::vector<uint8_t> adjacent_vals;
  int start_addr = -1;
  int last_addr = -1;
  for (const auto& [addr, value] : reg_map) {
    if (start_addr == -1) {
      // first register
      start_addr = addr;
      last_addr = addr;
      adjacent_vals.push_back(value);
    } else if (addr == last_addr + 1) {
      // contiguous address, keep adding
      adjacent_vals.push_back(value);
      last_addr = addr;
    } else {
      // non-contiguous address, write previous block
      // printf("start_addr 0x%04x, values:", start_addr);
      // for (auto v : adjacent_vals) printf(" 0x%02X", v);
      // printf("\n");

      this->setValues(start_addr, adjacent_vals);

      // reset for new block
      adjacent_vals.clear();
      adjacent_vals.push_back(value);
      start_addr = addr;
      last_addr = addr;
    }
  }

  // write the final block
  if (!adjacent_vals.empty()) {
    // printf("start_addr 0x%04x, values:", start_addr);
    // for (auto v : adjacent_vals) printf(" 0x%02X", v);
    // printf("\n");
    this->setValues(start_addr, adjacent_vals);
  }
}

std::map<int, std::map<int, uint8_t>> ECON::getRegisters(
    const std::map<int, std::map<int, uint8_t>>& selected) {
  // output map: page_id -> (register address -> value)
  std::map<int, std::map<int, uint8_t>> chip_reg;
  const int page_id = 0;  // always page 0

  std::map<int, uint8_t> all_regs;

  if (selected.empty()) {
    // if no specific registers are requested, read all registers
    // printf("[DEBUG] Selected map is empty — reading all registers.\n");
    for (const auto& [reg_addr, nbytes] : econ_reg_nbytes_lut_) {
      std::vector<uint8_t> values = getValues(reg_addr, nbytes);
      for (int i = 0; i < values.size(); ++i) {
        // printf("Read [0x%04x] = 0x%02x\n", reg_addr + i, values[i]);
        all_regs[reg_addr + i] = values[i];
      }
    }
  } else {
    // only read the registers in selected[0]
    const auto& reg_map = selected.at(page_id);
    for (const auto& [reg_addr, nbytes] : econ_reg_nbytes_lut_) {
      if (reg_map.find(reg_addr) != reg_map.end()) {
        std::vector<uint8_t> values = getValues(reg_addr, nbytes);
        for (int i = 0; i < (int)values.size(); ++i) {
          // printf("Read [0x%04x] = 0x%02x\n", reg_addr + i, values[i]);
          all_regs[reg_addr + i] = values[i];
        }
      }
    }
  }

  for (const auto& [reg, val] : all_regs) {
    chip_reg[page_id][reg] = val;
  }

  return chip_reg;
}

std::map<int, std::map<int, uint8_t>> ECON::applyParameters(
    const std::map<std::string, std::map<std::string, uint64_t>>&
        all_parameters) {
  auto parameters = compiler_.drop_read_only(all_parameters);
  /**
   * 1. get registers YAML file contains by compiling without defaults
   */
  auto touched_registers = compiler_.compile(parameters);
  /**
   * 2. get the current register values on the chip which is
   */
  auto chip_reg{getRegisters(touched_registers)};
  // copy of current chip values to return
  auto ret_val = chip_reg;
  /**
   * 3. compile this parameter onto those register values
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
   * 4. put these updated values onto the chip
   */
  this->setRegisters(chip_reg);
  return ret_val;
}

void ECON::applyParameter(const std::string& page, const std::string& param,
                          const uint64_t& val) {
  std::map<std::string, std::map<std::string, uint64_t>> p;
  p[page][param] = val;
  this->applyParameters(p);
}

void ECON::loadParameters(const std::string& file_path, bool prepend_defaults) {
  if (prepend_defaults) {
    /**
     * If we prepend defaults, then ALL of the parameters will be
     * touched and so we do NOT need to bother reading the current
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

std::map<std::string, std::map<std::string, uint64_t>> ECON::readParameters(
    const std::map<std::string, std::map<std::string, uint64_t>>& parameters,
    bool print_values) {
  auto touched_registers = compiler_.compile(parameters);
  auto chip_reg{getRegisters(touched_registers)};
  // decompile with little_endian and not being careful since we are not trying
  // to read all the chip values
  std::map<std::string, std::map<std::string, uint64_t>> parameter_values =
      compiler_.decompile(chip_reg, false, true);
  // print by default
  if (print_values) {
    for (const auto& [page_name, params] : parameter_values) {
      printf("%s:\n", page_name.c_str());
      for (const auto& [param_name, value] : params) {
        printf("  %s: 0x%lx (%lu)\n", param_name.c_str(), value, value);
      }
    }
  }
  return parameter_values;
}

std::map<std::string, std::map<std::string, uint64_t>> ECON::readParameters(
    const std::string& file_path) {
  std::map<std::string, std::map<std::string, uint64_t>> parameters;
  compiler_.extract(std::vector<std::string>{file_path}, parameters);
  return readParameters(parameters);
}

uint64_t ECON::readParameter(const std::string& page, const std::string& param,
                             bool print_values) {
  std::map<std::string, std::map<std::string, uint64_t>> p;
  p[page][param] = 0;
  auto values = this->readParameters(p, print_values);  // get the results
  return values[page][param];  // return the actual register value
}

void ECON::dumpSettings(const std::string& filename, bool should_decompile) {
  if (filename.empty()) {
    PFEXCEPTION_RAISE("Filename",
                      "No filename provided to dump econ settings.");
  }
  std::ofstream f{filename};
  if (not f.is_open()) {
    PFEXCEPTION_RAISE(
        "File", "Unable to open file " + filename + " in dump econ settings.");
  }

  // read all the pages and store them in memory
  std::map<int, std::map<int, uint8_t>> register_values{getRegisters({})};

  /*
  std::cout << "[DEBUG] Printing register_values contents:\n";
  for (const auto& [page, regs] : register_values) {
    std::cout << "Page 0x" << std::hex << page << " (" << std::dec << page <<
  "):\n"; for (const auto& [addr, val] : regs) { std::cout << "  Addr 0x" <<
  std::hex << std::setw(4) << std::setfill('0') << addr
                << " = 0x" << std::setw(2) << std::setfill('0') <<
  static_cast<int>(val)
                << " (" << std::dec << static_cast<int>(val) << ")\n";
    }
  }
  */

  if (should_decompile) {
    /**
     * decompile while being careful since we knowingly are attempting
     * to read ALL of the parameters on the chip
     */
    std::map<std::string, std::map<std::string, uint64_t>> parameter_values =
        compiler_.decompile(register_values, true, true);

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
    for (const auto& [_, regs] : register_values) {
      for (const auto& [reg, val] : regs) {
        f << reg << "," << packing::hex(val) << '\n';
      }
    }
  }

  f.flush();
}

/// compiler that also knows the ZS pages of the ECON-D
static Compiler full_compiler(const std::string& type) {
  return Compiler::get(type == "econd" ? "econd::with_zs" : type);
}

/// lpGBT I2C moves at most 16 bytes, keep 2 spare like the ZS writes
static constexpr int MAX_CHUNK = 14;

ECON::RegisterDiff ECON::compareParameters(
    const std::vector<std::string>& files) {
  auto compiler = full_compiler(type_);
  std::vector<std::map<std::string, std::map<std::string, uint64_t>>> layers;
  std::map<int, uint8_t> touched;
  for (const auto& f : files) {
    layers.emplace_back();
    compiler.extract(std::vector<std::string>{f}, layers.back());
    auto regs = compiler.compile(layers.back());
    for (const auto& [addr, val] : regs[0]) touched[addr] = 0;
  }

  // read contiguous runs of touched addresses
  std::map<int, std::map<int, uint8_t>> chip;
  auto it = touched.begin();
  while (it != touched.end()) {
    int start = it->first, n{0};
    while (it != touched.end() and it->first == start + n and n < MAX_CHUNK) {
      ++it;
      ++n;
    }
    auto vals = getValues(start, n);
    for (int i{0}; i < n; i++) chip[0][start + i] = vals.at(i);
  }

  auto want = chip;
  for (const auto& layer : layers) {
    for (const auto& [page, params] : layer) {
      for (const auto& [param, val] : params) {
        compiler.compile(upper_cp(page), upper_cp(param), val, want);
      }
    }
  }

  // only read-write bits are configuration
  auto masks = compiler.readback_masks()[0];
  auto mask_of = [&](int addr) {
    auto m = masks.find(addr);
    return (m == masks.end()) ? uint8_t(0xff) : m->second;
  };
  RegisterDiff diff;
  for (const auto& [addr, val] : want[0]) {
    uint8_t m = mask_of(addr);
    if (((chip[0].at(addr) ^ val) & m) == 0) continue;
    // read again, a garbled read is not a garbled register
    uint8_t got = getValues(addr, 1).at(0);
    // keep the other bits as read, a repair must not fire strobes
    if ((got ^ val) & m) diff[addr] = {got, uint8_t((got & ~m) | (val & m))};
  }
  return diff;
}

void ECON::repair(const RegisterDiff& diff) {
  for (const auto& [addr, vals] : diff) setValues(addr, {vals.second});
}

std::vector<std::string> ECON::describe(int addr, uint8_t bits) {
  return full_compiler(type_).describe(0, addr, bits);
}

int ECON::nLinks() {
  /**
   * We avoid using the compiler in order to inspect the ERX.NN.ENABLE
   * parameters because the compiler is slow.
   * https://github.com/LDMX-Software/pflib/issues/266
   */
  static const int ERX_RW = 0x3e4;
  std::vector<uint8_t> bytes(1);
  int n_links = 0;
  for (int ch = 0; ch < 12; ch++) {
    bytes = getValues(ERX_RW + ch, 1);
    if ((bytes[0] & 0x1) == 1) {
      n_links += 1;
    }
  }
  return n_links;
}

void ECON::print_status() {
  // request that the counters are synchronously copied from internal to
  // readable registers avoiding compiler overhead for these parameters since
  // the compiler is very slow
  if (type() == "econd") {
    setValue(0x40f, (1 << 2), 1);
  } else {
    setValue(0xce0, (1 << 1), 1);
  }
  // read fast command counters
  // the Fast Control block is the same for the ECON-T and ECON-D
  static const int fctrl_base = 0x3ab;
  static const std::vector<std::pair<std::string, int>> counters = {
      {"LOCK_COUNT", 0x1},
      {"BCR", 0x2},
      {"OCR", 0x3},
      {"L1A", 0x4},
      {"NZS", 0x5},
      {"CAL_PULSE_INT", 0x6},
      {"CAL_PULSE_EXT", 0x7},
      {"EBR", 0x8},
      {"ECR", 0x9},
      {"LINK_RESET_ROC_T", 0xa},
      {"LINK_RESET_ROC_D", 0xb},
      {"LINK_RESET_ECON_T", 0xc},
      {"LINK_RESET_ECON_D", 0xd},
      // skipping spare fcmd_count slots
      {"UNASSIGNED", 0x16},
      {"FC_ERROR", 0x17}};
  static const int locked = 1;
  static const int cmd_rx_inverted = 0;
  printf(" %18s: %d\n", "LOCKED",
         ((getValues(fctrl_base, 1).at(0) >> locked) & 0b1));
  printf(" %18s: %d\n", "CMD RX Inverted",
         ((getValues(fctrl_base, 1).at(0) >> cmd_rx_inverted) & 0b1));
  for (const auto& [counter, offset] : counters) {
    printf(" %18s: %d\n", counter.c_str(),
           getValues(fctrl_base + offset, 1).at(0));
  }

  /**
   * The PUSM state names are copied from the online ECON-D/T manual
   * https://econ-user-manual.docs.cern.ch/CommonBlocks/pusm/
   *
   * The numbering there is offset by one compared to the indices that
   * we are reading out from the chip, but I think that makes sense.
   */
  static const std::array<const char*, 9> pusm_state_names = {
      "RESET",         "IDLE",
      "RESET_PLL",     "WAIT_PLL_LOCK",
      "RESET_DLLS",    "WAIT_DLL_RESET_DONE",
      "WAIT_DLL_LOCK", "RESET_LOGIC_USING_DLL",
      "READY"};
  int pusm_state = getPUSMStateValue();
  const char* pusm_state_name =
      ((pusm_state >= 0 and pusm_state < pusm_state_names.size())
           ? pusm_state_names[pusm_state]
           : "???");

  printf(" %18s: %d\n", "PUSM Run Val", getPUSMRunValue());
  printf(" %18s: %d %s\n", "PUSM State Val", pusm_state, pusm_state_name);
  printf(" %18s: %d\n", "Run Mode", isRunMode());
}

TempParameters<ECON>::Builder ECON::testParameters() {
  return TempParameters<ECON>::Builder(*this);
}

}  // namespace pflib
