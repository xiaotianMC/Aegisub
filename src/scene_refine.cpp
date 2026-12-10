// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#include "scene_refine.h"
#include "ass_file.h"
#include "bilingual.h"
#include "subtitle_binding.h"
#include "timing_adjust.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <libaegisub/exception.h>
#include <tuple>
#include <wx/intl.h>

namespace scene_refine {
char const* Explain(Reason r) {
    switch (r) {
        case Reason::Aligned: return wxTRANSLATE("Aligned to a hard cut; voice is protected");
        case Reason::AudioUnknown: return wxTRANSLATE("Audio not verified: review before applying");
        case Reason::Voice: return wxTRANSLATE("Moving this boundary would remove detected speech");
        case Reason::Gradual: return wxTRANSLATE("Dissolve or fade: review the proposed boundary");
        case Reason::Protected: return wxTRANSLATE("Comment, empty text, drawing or timed effect: kept");
        case Reason::Group: return wxTRANSLATE("Group has different times or protected members: kept");
        case Reason::PartialGroup: return wxTRANSLATE("Select the whole binding group to refine it");
        case Reason::Crossing: return wxTRANSLATE("Crosses a cut: text kept whole for review");
        case Reason::Short: return wxTRANSLATE("Would make the subtitle too short");
        case Reason::Reading: return wxTRANSLATE("Would make the subtitle too fast to read");
        case Reason::Conflict: return wxTRANSLATE("Would reorder lines, overlap them or create a brief gap");
        case Reason::Overlap: return wxTRANSLATE("Existing overlap on this layer: kept");
        case Reason::Invalid: return wxTRANSLATE("Invalid time range: kept");
        default: return wxTRANSLATE("No suitable cut near this boundary");
    }
}
namespace {
bool Protected(AssDialogue const& line) {
    if (line.Comment || line.GetStrippedText().find_first_not_of(" \t\r\n") == std::string::npos) return true;
    if (!bilingual::ClearMarks(line.Effect.get()).empty()) return true;
    for (auto const& block : line.ParseTags()) {
        if (block->GetType() == AssBlockType::DRAWING) return true;
        if (block->GetType() != AssBlockType::OVERRIDE) continue;
        for (auto const& tag : static_cast<AssDialogueBlockOverride const&>(*block).Tags)
            if (tag.Name == "\\k" || tag.Name == "\\K" || tag.Name == "\\kf" || tag.Name == "\\ko" ||
                tag.Name == "\\t" || tag.Name == "\\move" || tag.Name == "\\fad" || tag.Name == "\\fade") return true;
    }
    return false;
}
bool Covered(Speech const& speech, int start, int end) {
    return std::any_of(speech.coverage.begin(), speech.coverage.end(), [&](Interval const& i) {
        return i.start <= start && i.end >= end;
    });
}
bool RemovesVoice(Speech const& speech, int a, int b) {
    return a < b && std::any_of(speech.voice.begin(), speech.voice.end(), [&](Interval const& v) {
        // Keep a small margin around soft onsets and trailing consonants.
        return a < v.end + 80 && b > v.start - 80;
    });
}
using Track = int;
// Only changed lines can introduce a new issue. Existing overlaps and gaps
// elsewhere must not block editing an unrelated, valid line.
std::set<int> Conflicts(std::vector<AssDialogueBase> const& old, std::vector<AssDialogueBase> const& rows,
    agi::vfr::Framerate const& fps, int min_gap, std::vector<Change> const& changes) {
    std::map<int, AssDialogueBase const*> before;
    for (auto const& r : old) before[r.Id] = &r;
    std::map<Track, std::vector<AssDialogueBase const*>> tracks;
    for (auto const& r : rows) if (!r.Comment) tracks[r.Layer].push_back(&r);
    std::map<int, size_t> units;
    for (size_t i = 0; i < changes.size(); ++i) for (int id : changes[i].ids) units[id] = i;
    std::set<int> bad;
    auto changed = [&](AssDialogueBase const& r) {
        auto b = before.at(r.Id);
        return r.Start != b->Start || r.End != b->End;
    };
    for (auto& [track, sorted] : tracks) {
        std::stable_sort(sorted.begin(), sorted.end(), [&](auto a, auto b) { return before.at(a->Id)->Start < before.at(b->Id)->Start; });
        for (size_t i = 1; i < sorted.size(); ++i) {
            auto a = sorted[i - 1], b = sorted[i];
            if (before.at(a->Id)->End <= before.at(b->Id)->Start && a->Start > b->Start) {
                if (changed(*a)) bad.insert(a->Id);
                if (changed(*b)) bad.insert(b->Id);
            }
        }
        std::stable_sort(sorted.begin(), sorted.end(), [](auto a, auto b) { return a->Start < b->Start; });
        AssDialogueBase const* longest = nullptr;
        for (auto r : sorted) {
            bool same_unit = longest && units.contains(longest->Id) && units.contains(r->Id) && units.at(longest->Id) == units.at(r->Id);
            if (longest && !same_unit && (changed(*longest) || changed(*r))) {
                auto a = before.at(longest->Id), b = before.at(r->Id);
                int old_overlap = std::max(0, std::min<int>(a->End, b->End) - std::max<int>(a->Start, b->Start));
                int overlap = std::max(0, std::min<int>(longest->End, r->End) - std::max<int>(longest->Start, r->Start));
                int gap = int(r->Start) - int(longest->End);
                int old_gap = int(b->Start) - int(a->End);
                bool flicker = gap > 0 && gap < min_gap && (old_gap <= 0 || old_gap >= min_gap) &&
                    fps.FrameAtTime(r->Start, agi::vfr::START) > fps.FrameAtTime(longest->End, agi::vfr::END) + 1;
                if (overlap > old_overlap || flicker) {
                    if (changed(*longest)) bad.insert(longest->Id);
                    if (changed(*r)) bad.insert(r->Id);
                }
            }
            if (!longest || r->End > longest->End) longest = r;
        }
    }
    return bad;
}
}

Plan Prepare(AssFile const& file, std::set<int> const& targets, std::vector<Cut> cuts,
    int frame_count, agi::vfr::Framerate const& fps, Options const& options, Speech const& speech,
    std::function<bool()> const& cancelled) {
    Plan plan;
    plan.fps = fps; plan.frame_count = frame_count; plan.options = options;
    std::vector<AssDialogue const*> rows;
    std::map<int, size_t> index;
    for (auto const& row : file.Events) {
        index[row.Id] = rows.size(); rows.push_back(&row); plan.original.push_back(row);
    }
    if (!fps.IsLoaded() || frame_count <= 0) return plan;
    std::erase_if(cuts, [&](Cut const& c) { return c.frame <= 0 || c.frame >= frame_count; });
    std::sort(cuts.begin(), cuts.end(), [](Cut const& a, Cut const& b) { return a.frame < b.frame; });
    std::vector<size_t> parent(rows.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto root = [&](size_t i) { while (parent[i] != i) i = parent[i]; return i; };
    auto join = [&](size_t a, size_t b) { parent[root(b)] = root(a); };
    std::map<std::string, size_t> bindings;
    for (size_t i = 0; i < rows.size(); ++i) {
        auto binding = GetSubtitleBinding(file, *rows[i]);
        if (!binding.empty()) {
            auto [p, added] = bindings.emplace(binding, i);
            if (!added) join(i, p->second);
        }
        if (bilingual::IsSource(*rows[i]))
            if (auto partner = bilingual::Partner(file, *rows[i])) join(i, index.at(partner->Id));
    }
    std::map<size_t, std::vector<size_t>> groups;
    for (size_t i = 0; i < rows.size(); ++i) groups[root(i)].push_back(i);
    std::set<int> overlapping;
    std::map<Track, std::vector<AssDialogue const*>> tracks;
    for (auto r : rows) if (!r->Comment) tracks[r->Layer].push_back(r);
    for (auto& [track, sorted] : tracks) {
        std::stable_sort(sorted.begin(), sorted.end(), [](auto a, auto b) { return a->Start < b->Start; });
        AssDialogue const* longest = nullptr;
        for (auto r : sorted) {
            if (longest && root(index.at(r->Id)) != root(index.at(longest->Id)) && r->Start < longest->End) {
                overlapping.insert(r->Id); overlapping.insert(longest->Id);
            }
            if (!longest || r->End > longest->End) longest = r;
        }
    }
    struct Boundary { int time; bool hard; };
    std::vector<Boundary> boundaries[2];
    for (bool end : {false, true}) for (auto cut : cuts) {
        int frame = cut.frame - (end ? 1 : 0);
        int time = agi::Time(fps.TimeAtFrame(frame, end ? agi::vfr::END : agi::vfr::START));
        if (fps.FrameAtTime(time, end ? agi::vfr::END : agi::vfr::START) == frame)
            boundaries[end].push_back({time, cut.hard});
    }
    for (auto const& [key, group] : groups) {
        if (cancelled && cancelled()) throw agi::UserCancelException("cancelled");
        if (std::none_of(group.begin(), group.end(), [&](size_t i) { return targets.contains(rows[i]->Id); })) continue;
        auto first = rows[group.front()];
        Change c;
        c.row = static_cast<int>(group.front()); c.text = first->GetStrippedText();
        for (auto i : group) if (c.text.empty() || bilingual::IsSource(*rows[i])) c.text = rows[i]->GetStrippedText();
        c.start = c.new_start = first->Start; c.end = c.new_end = first->End;
        bool protected_member = false, mixed = false, partial = false, overlap = false;
        for (auto i : group) {
            c.ids.push_back(rows[i]->Id);
            mixed |= rows[i]->Start != first->Start || rows[i]->End != first->End;
            if (!targets.contains(rows[i]->Id) && !GetSubtitleBinding(file, *rows[i]).empty()) partial = true;
            overlap |= overlapping.contains(rows[i]->Id);
        }
        // Check protection independently so an empty translation cannot
        // accidentally clear a protected source or another bound member.
        protected_member = std::any_of(group.begin(), group.end(), [&](size_t i) {
            return !(bilingual::IsTarget(*rows[i]) && rows[i]->Text.get().empty() && group.size() > 1) && Protected(*rows[i]);
        });
        if (protected_member || mixed || partial || overlap || c.end <= c.start || c.start < 0) {
            c.state = State::Skipped;
            c.reason = partial ? Reason::PartialGroup : mixed ? Reason::Group : protected_member ? Reason::Protected : overlap ? Reason::Overlap : Reason::Invalid;
            plan.changes.push_back(std::move(c)); continue;
        }
        auto candidates = [&](bool end) {
            int old = end ? c.end : c.start;
            int old_frame = fps.FrameAtTime(old, end ? agi::vfr::END : agi::vfr::START);
            std::vector<Boundary> found{{old, true}};
            auto at = std::lower_bound(cuts.begin(), cuts.end(), old_frame + (end ? 1 : 0), [](Cut const& c, int f) { return c.frame < f; });
            if (at != cuts.end() && at->frame == old_frame + (end ? 1 : 0)) return found;
            auto const& times = boundaries[end];
            auto begin = std::lower_bound(times.begin(), times.end(), old - options.distances.Limit(end, false), [](Boundary b, int t) { return b.time < t; });
            for (auto i = begin; i != times.end() && i->time <= old + options.distances.Limit(end, true); ++i)
                if (i->time != old) found.push_back(*i);
            return found;
        };
        auto starts = candidates(false), ends = candidates(true);
        std::tuple<int, int, int> best{-1, -1, -2147483647};
        Reason rejected = Reason::NoCut;
        for (auto start : starts) for (auto end : ends) {
            int moved = (start.time != c.start) + (end.time != c.end);
            if (!moved) continue;
            if (start.time < 0 || end.time > fps.TimeAtFrame(frame_count - 1, agi::vfr::END) || end.time <= start.time) { rejected = Reason::Invalid; continue; }
            if (end.time - start.time < options.checks.min_duration) { rejected = Reason::Short; continue; }
            bool fast = false;
            for (auto i : group) {
                auto const& text = rows[i]->Text.get();
                int before = CharactersPerSecond(text, c.end - c.start, options.checks.ignore_whitespace, options.checks.ignore_punctuation);
                int after = CharactersPerSecond(text, end.time - start.time, options.checks.ignore_whitespace, options.checks.ignore_punctuation);
                fast |= after >= options.checks.cps_error && after > before;
            }
            if (fast) { rejected = Reason::Reading; continue; }
            if (RemovesVoice(speech, c.start, start.time) || RemovesVoice(speech, end.time, c.end)) { rejected = Reason::Voice; continue; }
            bool known = (start.time == c.start || Covered(speech, std::min(c.start, start.time), std::max(c.start, start.time))) &&
                (end.time == c.end || Covered(speech, std::min(c.end, end.time), std::max(c.end, end.time)));
            bool hard = (start.time == c.start || start.hard) && (end.time == c.end || end.hard);
            auto rank = std::tuple{known && hard ? 1 : 0, moved, -std::abs(start.time - c.start) - std::abs(end.time - c.end)};
            if (rank <= best) continue;
            best = rank; c.new_start = start.time; c.new_end = end.time;
            c.state = known && hard ? State::Ready : State::Review;
            c.reason = !hard ? Reason::Gradual : known ? Reason::Aligned : Reason::AudioUnknown;
        }
        bool crossing = std::any_of(cuts.begin(), cuts.end(), [&](Cut const& cut) {
            int t = fps.TimeAtFrame(cut.frame, agi::vfr::START); return t > c.new_start && t < c.new_end;
        });
        if (c.Changed() && crossing) {
            c.state = State::Review; c.reason = Reason::Crossing;
        }
        else if (!c.Changed()) {
            c.reason = rejected;
            if (rejected == Reason::NoCut && crossing) c.reason = Reason::Crossing;
        }
        plan.changes.push_back(std::move(c));
    }
    // Validate against proposed neighbours together. Revert conflicting units
    // conservatively; no independent snap may push another line out of view.
    for (;;) {
        auto proposed = plan.original;
        for (auto const& c : plan.changes) if (c.Selectable())
            for (int id : c.ids) { auto& r = proposed[index.at(id)]; r.Start = c.new_start; r.End = c.new_end; }
        auto bad = Conflicts(plan.original, proposed, fps, options.checks.min_gap, plan.changes);
        bool reverted = false;
        for (auto& c : plan.changes) if (c.Selectable() && std::any_of(c.ids.begin(), c.ids.end(), [&](int id) { return bad.contains(id); })) {
            c.new_start = c.start; c.new_end = c.end; c.state = State::Skipped; c.reason = Reason::Conflict; reverted = true;
        }
        if (!reverted) break;
    }
    std::sort(plan.changes.begin(), plan.changes.end(), [](Change const& a, Change const& b) { return a.row < b.row; });
    return plan;
}

std::vector<AssDialogueBase> Selected(Plan const& plan, std::set<size_t> const& choices, std::string& error) {
    error.clear();
    auto proposed = plan.original;
    std::map<int, size_t> index;
    for (size_t i = 0; i < proposed.size(); ++i) index[proposed[i].Id] = i;
    std::set<int> touched;
    for (auto choice : choices) {
        if (choice >= plan.changes.size() || !plan.changes[choice].Selectable()) {
            error = Explain(Reason::Invalid); return {};
        }
        auto const& c = plan.changes[choice];
        for (int id : c.ids) {
            auto p = index.find(id);
            if (p == index.end() || !touched.insert(id).second) { error = Explain(Reason::Invalid); return {}; }
            auto& r = proposed[p->second]; r.Start = c.new_start; r.End = c.new_end;
        }
    }
    if (!Conflicts(plan.original, proposed, plan.fps, plan.options.checks.min_gap, plan.changes).empty()) {
        error = Explain(Reason::Conflict); return {};
    }
    std::vector<AssDialogueBase> updates;
    for (auto const& r : proposed) if (touched.contains(r.Id)) updates.push_back(r);
    return updates;
}
}
