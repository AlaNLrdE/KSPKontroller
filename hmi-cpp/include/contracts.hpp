// The CONTRACTS flight scene's data (user, 2026-12-03): the career's active contracts, and those finished since the
// player was last at the Space Center (user, 2026-12-04), as KSPSerialIO.Hmi's KSPHMIFlight.Contracts reports them
// (format v1, docs/hmi.rst "CONTRACTS scene"; the shared fixture tests/data/contracts_report_v1.txt):
//   v=1 mode=career count=N
//   ut=SECONDS
//   funds=152340.5 / reputation=245.3 / science=512.4      (each only when the game keeps it)
//   contract title=... agent=... prestige=0..2 accepted=UT [deadline=UT] advance= completion= failure= science=
//            reputation= reputation_failure= id=N state=active|completed|failed|cancelled|expired|... [finished=UT]
//   param depth=0.. state=incomplete|complete|failed optional=0|1 title=...   (the last contract's tree)
// Text values are percent-encoded UTF-8; unknown words and lines are ignored (a contract without state= is
// active: plugin 0.19.9.0). ContractWatcher turns two reports in a row into the events the Pi announces in a
// popup (contractpopup.hpp). Pure logic (no SDL).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ksphmi {

struct ContractParam {
    enum class State { Incomplete, Complete, Failed };
    int depth = 0;  ///< 0: the contract's own parameter, 1: its child, ...
    State state = State::Incomplete;
    bool optional = false;
    std::string title;
};

struct Contract {
    /// KSP's Contract.State as the report words it; Other for a word this HMI does not know.
    enum class Status { Active, Completed, Failed, Cancelled, Expired, Withdrawn, Other };
    std::string title, agent;
    std::string id;                  ///< KSP's ContractID ("" from plugin 0.19.9.0): matches a contract across reports
    Status status = Status::Active;
    std::optional<double> finished;  ///< UT it was completed, failed, ...; none while active
    int prestige = 0;                ///< 0 trivial, 1 significant, 2 exceptional (KSP's stars minus one)
    double accepted = 0;             ///< UT
    std::optional<double> deadline;  ///< UT; none for contracts without one
    double advance = 0, completion = 0, failure = 0;  ///< funds
    double science = 0, reputation = 0, reputation_failure = 0;
    std::vector<ContractParam> params;
    /// The required top-level parameters done and in all (optional ones and children are left out).
    int done() const;
    int required() const;
    bool failing() const;  ///< a parameter has failed
    bool active() const { return status == Status::Active; }
};

/// "COMPLETED", "FAILED", "CANCELLED", "EXPIRED", "WITHDRAWN", "FINISHED" (Other) or "ACTIVE".
const char* contract_status_label(Contract::Status s);

struct ContractsReport {
    std::string mode = "none";       ///< career, science, sandbox, ... or none
    double ut = 0;                   ///< the game's UT when the plugin built it
    std::optional<double> funds, reputation, science;
    std::vector<Contract> contracts;
};

/// Nothing (and why, in `error`) when the first line is not "v=1 ..." or a value is malformed.
std::optional<ContractsReport> parse_contracts(const std::string& text, std::string* error = nullptr);

/// Display order: the active contracts first, soonest deadline first and those without one last, then the finished
/// ones, the most recently finished first; otherwise the game's order.
std::vector<const Contract*> contracts_by_deadline(const ContractsReport& r);

/// Something the Pi announces in a popup (user, 2026-12-04): a contract finished, or one of an active contract's
/// parameters completed or failed.
struct ContractEvent {
    enum class Kind { Completed, Failed, Cancelled, Expired, Withdrawn, Finished, ParamComplete, ParamFailed };
    uint64_t seq = 0;  ///< rises by one per event of a ContractWatcher, never reused
    Kind kind = Kind::Completed;
    std::string contract;  ///< the contract's title
    std::string param;     ///< parameter events: the parameter's title
    /// Completed: the rewards; Failed, Cancelled, Expired: the penalties (positive numbers, lost). Funds include
    /// no advance.
    double funds = 0, science = 0, reputation = 0;
    bool contract_event() const { return kind != Kind::ParamComplete && kind != Kind::ParamFailed; }
};

/// The events between two reports in a row: a contract active in `before` and finished in `after` (or new in
/// `after`, already finished after `before` was built), and a parameter of a contract still active whose state
/// became complete or failed. None when `after` is older than `before` (a quickload or a revert) or of another game
/// mode. Contracts are matched by id, else by title and agency; parameters by depth and title, in order.
std::vector<ContractEvent> contract_events(const ContractsReport& before, const ContractsReport& after);

/// Watches the reports of one connection: the first report after reset() is only a baseline (no popup on a
/// reconnect or a scene load), each later one adds contract_events() to recent() with rising sequence numbers.
class ContractWatcher {
public:
    static constexpr size_t KEEP = 16;  ///< events kept in recent()
    /// A new report (the same pointer again changes nothing). Returns the events it added.
    std::vector<ContractEvent> feed(const std::shared_ptr<const ContractsReport>& report);
    /// The next report is a baseline again; recent() and the sequence numbers are kept.
    void reset() { last_.reset(); }
    /// The newest events, oldest first (null before the first); a new vector on every change.
    std::shared_ptr<const std::vector<ContractEvent>> recent() const { return recent_; }

private:
    std::shared_ptr<const ContractsReport> last_;
    std::shared_ptr<const std::vector<ContractEvent>> recent_;
    uint64_t seq_ = 0;
};

/// The demo source's report: the shared fixture's text.
const std::string& demo_contracts_text();
/// The fixture parsed, with its UT and every contract's dates moved so that the report was built at `ut` (the
/// deadlines stay as far ahead as in the fixture). Null if the fixture does not parse.
std::shared_ptr<const ContractsReport> demo_contracts_report(double ut);
/// --demo's report `elapsed` seconds after start (the fixture at `ut`), with a popup to show: from DEMO_PARAM_AT the
/// rescue contract's last requirement is complete, from DEMO_DONE_AT the contract itself is completed.
constexpr double DEMO_PARAM_AT = 2.0, DEMO_DONE_AT = 4.0;
std::shared_ptr<const ContractsReport> demo_contracts_report(double ut, double elapsed);

}  // namespace ksphmi
