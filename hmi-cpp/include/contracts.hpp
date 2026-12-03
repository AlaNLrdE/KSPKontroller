// The CONTRACTS flight scene's data (user, 2026-12-03): the career's active contracts as KSPSerialIO.Hmi's
// KSPHMIFlight.Contracts reports them (format v1, docs/hmi.rst "CONTRACTS scene"; the shared fixture
// tests/data/contracts_report_v1.txt):
//   v=1 mode=career count=N
//   ut=SECONDS
//   funds=152340.5 / reputation=245.3 / science=512.4      (each only when the game keeps it)
//   contract title=... agent=... prestige=0..2 accepted=UT [deadline=UT] advance= completion= failure= science=
//            reputation= reputation_failure=
//   param depth=0.. state=incomplete|complete|failed optional=0|1 title=...   (the last contract's tree)
// Text values are percent-encoded UTF-8; unknown words and lines are ignored. Pure logic (no SDL).
#pragma once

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
    std::string title, agent;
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
};

struct ContractsReport {
    std::string mode = "none";       ///< career, science, sandbox, ... or none
    double ut = 0;                   ///< the game's UT when the plugin built it
    std::optional<double> funds, reputation, science;
    std::vector<Contract> contracts;
};

/// Nothing (and why, in `error`) when the first line is not "v=1 ..." or a value is malformed.
std::optional<ContractsReport> parse_contracts(const std::string& text, std::string* error = nullptr);

/// Display order: soonest deadline first, contracts without one last, otherwise the game's order.
std::vector<const Contract*> contracts_by_deadline(const ContractsReport& r);

/// The demo source's report: the shared fixture's text.
const std::string& demo_contracts_text();
/// The fixture parsed, with its UT and every contract's dates moved so that the report was built at `ut` (the
/// deadlines stay as far ahead as in the fixture). Null if the fixture does not parse.
std::shared_ptr<const ContractsReport> demo_contracts_report(double ut);

}  // namespace ksphmi
