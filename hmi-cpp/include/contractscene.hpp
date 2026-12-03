// The CONTRACTS flight scene (user, 2026-12-03): the career's active contracts while flying, reached like every
// flight scene with Ctrl+"+" / Ctrl+"-", the ribbon tabs or the game PC's numpad * and / (the numpad scene
// remote). A PROGRAM strip (funds, reputation, science, active contracts, the next deadline) above a card per
// contract: stars, title, done / required parameters, deadline countdown, agency, rewards and the parameter tree
// with a mark per state. Soonest deadline first; when the cards do not fit, pages turn every 12 s and a click on the
// list or NEXT PAGE turns one at once. Read only. One layout for every skin, drawn with its CockpitPainter.
#pragma once

#include <optional>
#include <vector>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "contracts.hpp"
#include "model.hpp"

namespace ksphmi {

struct ContractsSceneLayout {
    RibbonLayout ribbon;
    Rect summary, list, next, page;
    std::vector<Rect> cells;  ///< the PROGRAM strip's readouts: funds, reputation, science, active, next deadline
};
ContractsSceneLayout contracts_scene_layout(const Canvas& c);

/// One contract's card on a page: its rectangle and how many parameter rows fit (the rest is "+N MORE").
struct ContractCard {
    const Contract* contract = nullptr;
    Rect r;
    size_t rows = 0;
};
/// The cards in `order`, packed down one column then the next (two columns on a wide list), page after page.
/// Every card gets a page; a card taller than a column keeps the rows that fit.
std::vector<std::vector<ContractCard>> contract_pages(const Rect& list, double u, const std::vector<const Contract*>& order);

/// What a click on the CONTRACTS scene hits: a ribbon tab (its FlightScene index) or the next page.
struct ContractsHit {
    enum Kind { Tab, NextPage } kind = Tab;
    int index = 0;
};
std::optional<ContractsHit> contracts_scene_hit(const ContractsSceneLayout& l, int x, int y);

/// Draw the scene below the skin's header: the art pass (ribbon, frames, captions, unlit NEXT PAGE) or the live
/// pass (lit tab, values, cards). `page_offset`: pages turned by hand, added to the timed turning at `now`.
void paint_contracts_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, double now, int page_offset);

}  // namespace ksphmi
