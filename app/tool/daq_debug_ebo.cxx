#include "daq_debug_ebo.h"

#include "daq_run.h"

ENABLE_LOGGING();

struct EBO {
  int event;
  int bx;
  int orbit;
  bool operator==(const EBO& other) {
    return event == other.event and bx == other.bx and orbit == other.orbit;
  }
  void from(const pflib::packing::DAQLinkFrame& l) {
    event = l.event;
    bx = l.bx;
    orbit = l.orbit;
  }
  friend inline std::ostream& operator<<(std::ostream& o, const EBO& self) {
    return (o << self.event << " " << self.bx << " " << self.orbit);
  }
};

void daq_debug_ebo(Target* tgt) {
  int nevents = pftool::readline_int("How many events? ", 100);
  pftool::state.daq_rate =
      pftool::readline_int("Readout rate? (Hz) ", pftool::state.daq_rate);

  std::string fname = pftool::readline_path("checkebo", ".csv");
  const auto& mapping = tgt->getRocErxMapping();
  EBO last, next;
  int event_occ;
  int i_event{0};
  int n_l1a{0}, n_l1a_last{0};
  DecodeAndWriteToCSV checker(
      fname, [](std::ofstream& f) { f << "sample,roc,half,event,bx,orbit\n"; },
      [&](std::ofstream& f,
          const pflib::packing::MultiSampleECONDEventPacket& ep) {
        int new_event_occ = tgt->daq().getEventOccupancy();
        if (new_event_occ != event_occ) {
          pflib_log(info) << i_event << " event occupancy change " << event_occ
                          << " -> " << new_event_occ;
          event_occ = new_event_occ;
        }
        next.from(ep.samples[0].links[0]);
        if (next == last) {
          pflib_log(info) << i_event << " repeat EBO: " << next;
        } else if (next.event == last.event) {
          pflib_log(info) << i_event << " repeat Event: "
                          << " last: " << last << " next: " << next;
        } else if (next.event != ((last.event + 1) % 64)) {
          pflib_log(info) << i_event << " non-incremented event: "
                          << " last: " << last << " next: " << next;
        } else if (next.bx != last.bx) {
          pflib_log(info) << i_event << " changed BX " << last.bx << " -> "
                          << next.bx;
        }
        last = next;
        auto cnt = tgt->fc().getCmdCounters();
        n_l1a = cnt["L1A"];
        if (n_l1a != n_l1a_last + 1) {
          pflib_log(info) << i_event
                          << " abnormal L1A counter increment: " << n_l1a_last
                          << " -> " << n_l1a << " EBO: " << next;
        }
        n_l1a_last = n_l1a;
        for (int i_sample{0}; i_sample < ep.samples.size(); i_sample++) {
          for (int i_erx{0}; i_erx < ep.samples.at(i_sample).links.size();
               i_erx++) {
            auto [roc, half] = mapping.toROCHalf(i_erx);
            const auto& link{ep.samples[i_sample].links[i_erx]};
            f << i_sample << ',' << roc << ',' << half << ',' << link.event
              << ',' << link.bx << ',' << link.orbit << '\n';
          }
        }
        i_event++;
      },
      tgt->nrocs() * 2);
  tgt->setup_run(1, pftool::state.daq_format_mode,
                 pftool::state.daq_contrib_id);
  tgt->fc().resetCounters();
  event_occ = tgt->daq().getEventOccupancy();
  pflib_log(info) << "starting with event occupancy: " << event_occ;
  daq_run(tgt, "PEDESTAL", checker, nevents, pftool::state.daq_rate);
}
