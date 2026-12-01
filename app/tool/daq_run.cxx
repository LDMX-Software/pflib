#include "daq_run.h"

#include <sys/time.h>

#include "pflib/Exception.h"
#include "pflib/packing/BufferReader.h"
#include "pftool.h"

ENABLE_LOGGING();

void daq_run(Target* tgt, const std::string& cmd, DAQRunConsumer& consumer,
             int nevents, int rate) {
  static const std::unordered_map<std::string,
                                  std::function<void(pflib::FastControl&)>>
      cmds = {{"PEDESTAL", [](pflib::FastControl& fc) { fc.sendROR(); }},
              {"CHARGE", [](pflib::FastControl& fc) { fc.chargepulse(); }},
              {"LED", [](pflib::FastControl& fc) { fc.ledpulse(); }}};
  if (cmds.find(cmd) == cmds.end()) {
    PFEXCEPTION_RAISE("UnknownCMD",
                      "Command " + cmd + " is not one of the daq_run options.");
  }
  auto trigger{cmds.at(cmd)};

  // the capture buffer holds one RoR: warn if pass-through packets would not
  // fit (2 header words + CRC, 2 eRx per ROC of 2 header + 37 channel words)
  static const int CAPTURE_BUFFER_WORDS = 4096;
  if (pftool::state.daq_format_mode == Target::DaqFormat::ECOND_SW_HEADERS) {
    int samples = tgt->daq().samples_per_ror();
    int words = samples * (3 + 2 * 39 * tgt->nrocs());
    if (words > CAPTURE_BUFFER_WORDS) {
      pflib_log(warn) << samples << " samples/RoR x " << tgt->nrocs()
                      << " ROCs is up to " << words
                      << " words per RoR in pass-through, more than the "
                      << CAPTURE_BUFFER_WORDS
                      << "-word capture buffer: expect truncated or corrupt "
                         "events, use fewer samples or zero suppression";
    }
  }

  // wait this long for the whole RoR to be captured before reading it
  static const double EVENT_TIMEOUT_SEC = 0.1;
  bool wait_for_event{true};

  consumer.start_run();

  timeval tv0, tvi;
  gettimeofday(&tv0, 0);
  for (int ievt = 0; ievt < nevents; ievt++) {
    if (ievt % 100 == 0 and ievt > 99) {
      // status on every 100 events after the first 100
      pflib_log(info) << ievt << " events done";
    }

    pflib_log(trace) << "daq event occupancy pre-L1A    : "
                     << tgt->daq().getEventOccupancy();
    trigger(tgt->fc());

    pflib_log(trace) << "daq event occupancy post-L1A   : "
                     << tgt->daq().getEventOccupancy();
    gettimeofday(&tvi, 0);
    double runsec =
        (tvi.tv_sec - tv0.tv_sec) + (tvi.tv_usec - tv0.tv_usec) / 1e6;
    double targettime = (ievt + 1.0) / rate;
    int usec_ahead = int((targettime - runsec) * 1e6);
    pflib_log(trace) << " at " << runsec << "s instead of " << targettime
                     << "s aheady by " << usec_ahead << "us";
    if (usec_ahead > 100) {
      usleep(usec_ahead);
    }

    pflib_log(trace) << "daq event occupancy after pause: "
                     << tgt->daq().getEventOccupancy();

    // reading before all samples arrived returns partial or stale packets
    if (wait_for_event) {
      timeval tw0, twi;
      gettimeofday(&tw0, 0);
      while (not tgt->has_event()) {
        usleep(100);
        gettimeofday(&twi, 0);
        if ((twi.tv_sec - tw0.tv_sec) + (twi.tv_usec - tw0.tv_usec) / 1e6 >
            EVENT_TIMEOUT_SEC) {
          pflib_log(warn) << "event " << ievt << " not captured after "
                          << EVENT_TIMEOUT_SEC
                          << " s, reading anyway and no longer waiting";
          wait_for_event = false;
          break;
        }
      }
    }

    std::vector<uint32_t> event = tgt->read_event();
    pflib_log(trace) << "daq event occupancy after read : "
                     << tgt->daq().getEventOccupancy();
    pflib_log(debug) << "event " << ievt << " has " << event.size()
                     << " 32-bit words";
    if (event.size() == 0) {
      pflib_log(warn) << "event " << ievt
                      << " did not have any words, skipping.";
    } else {
      consumer.consume(event);
    }
  }

  consumer.end_run();
}

DecodeAndWrite::DecodeAndWrite(int n_links) : ep_{n_links} {}

WriteToBinaryFile::WriteToBinaryFile(const std::string& file_name)
    : file_name_{file_name}, fp_{fopen(file_name.c_str(), "a")} {
  if (not fp_) {
    PFEXCEPTION_RAISE("FileOpen", "Unable to open " + file_name_);
  }
}

WriteToBinaryFile::~WriteToBinaryFile() {
  if (fp_) fclose(fp_);
  fp_ = 0;
}

void WriteToBinaryFile::consume(std::vector<uint32_t>& event) {
  fwrite(&(event[0]), sizeof(uint32_t), event.size(), fp_);
}

void DecodeAndWrite::consume(std::vector<uint32_t>& event) {
  // we have to manually check the size so that we can do the reinterpret_cast
  if (event.size() == 0) {
    pflib_log(warn) << "event with zero words passed in, skipping";
    return;
  }
  // reinterpret the 32-bit words into a vector of bytes which is
  // what is consummed by the BufferReader
  const auto& buffer{*reinterpret_cast<const std::vector<uint8_t>*>(&event)};
  pflib::packing::BufferReader r{buffer};

  r >> ep_;
  write_event(ep_);
}

DecodeAndWriteToCSV::DecodeAndWriteToCSV(
    const std::string& file_name,
    std::function<void(std::ofstream&)> write_header,
    std::function<void(std::ofstream& f,
                       const pflib::packing::MultiSampleECONDEventPacket&)>
        write_event,
    int n_links)
    : DecodeAndWrite(n_links), file_{file_name}, write_event_{write_event} {
  if (not file_) {
    PFEXCEPTION_RAISE("FileOpen",
                      "unable to open " + file_name + " for writing");
  }
  write_header(file_);
}

void DecodeAndWriteToCSV::write_event(
    const pflib::packing::MultiSampleECONDEventPacket& ep) {
  write_event_(file_, ep);
}

DecodeAndWriteToCSV all_channels_to_csv(const std::string& file_name,
                                        int n_links) {
  return DecodeAndWriteToCSV(
      file_name,
      [](std::ofstream& f) {
        f << std::boolalpha;
        f << pflib::packing::MultiSampleECONDEventPacket::to_csv_header << '\n';
      },
      [](std::ofstream& f,
         const pflib::packing::MultiSampleECONDEventPacket& ep) {
        ep.to_csv(f);
      },
      n_links);
}

DecodeAndBuffer::DecodeAndBuffer(std::size_t nevents, int n_links)
    : DecodeAndWrite(n_links) {
  set_buffer_size(nevents);
}

void DecodeAndBuffer::write_event(
    const pflib::packing::MultiSampleECONDEventPacket& ep) {
  if (ep_buffer_.size() > ep_buffer_.capacity()) {
    pflib_log(warn) << "Trying to push more elements to buffer than allocated "
                       "capacity. Skipping!";
    return;
  }
  ep_buffer_.push_back(ep);
}

void DecodeAndBuffer::start_run() { ep_buffer_.clear(); }

const std::vector<pflib::packing::MultiSampleECONDEventPacket>&
DecodeAndBuffer::get_buffer() const {
  return ep_buffer_;
}

void DecodeAndBuffer::set_buffer_size(std::size_t nevents) {
  ep_buffer_.reserve(nevents);
}
