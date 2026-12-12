// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#include "animation_timeline.h"
#include "ass_dialogue.h"
#include "ass_file.h"
#include <algorithm>
#include <numeric>
#include <set>

namespace animation_timeline {
int AssignTracks(std::vector<Block>& blocks) {
    std::vector<size_t> order(blocks.size());
    std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){return blocks[a].start_ms<blocks[b].start_ms;});
    std::vector<int> ends;
    // ponytail: a linear first-free scan keeps track ordering predictable;
    // replace it with indexed free tracks if measured episode scale needs it.
    for(auto i:order) {
        auto& b=blocks[i]; b.track=-1;
        b.valid_time=b.start_ms>=0 && b.end_ms>b.start_ms;
        if(!b.valid_time) continue;
        auto free=std::find_if(ends.begin(),ends.end(),[&](int end){return end<=b.start_ms;});
        b.track=int(free-ends.begin());
        if(free==ends.end()) ends.push_back(b.end_ms); else *free=b.end_ms;
    }
    return int(ends.size());
}
int Model::SourceForRow(int row) const {
    if(auto i=output_sources.find(row);i!=output_sources.end()) return i->second;
    return std::any_of(blocks.begin(),blocks.end(),[&](auto const& b){return b.source_id==row;}) ? row : 0;
}
Model Build(AssFile const& file) {
    Model model;
    std::map<std::string,animation_group::View> groups;
    std::set<std::string> broken;
    // Inspect each group once, using the existing ownership validator. That
    // validator scans the document; cache an ownership index if S7 profiling
    // shows this quadratic group/document pass is a bottleneck.
    for(auto const& row:file.Events) {
        try {
            auto uid=animation_group::GroupForRow(file,row);
            if(uid.empty() || groups.count(uid) || broken.count(uid)) continue;
            try { groups.emplace(uid,animation_group::Inspect(file,uid)); }
            catch(std::exception const&) { broken.insert(uid); }
        } catch(std::exception const&) { ++model.unreadable_groups; }
    }
    model.unreadable_groups+=int(broken.size());
    std::map<int,std::pair<std::string,std::string>> sources;
    for(auto const& [uid,g]:groups) {
        for(auto const& [sid,id]:g.sources) sources.emplace(id,std::pair{uid,sid});
        model.output_sources.insert(g.output_sources.begin(),g.output_sources.end());
    }
    for(auto const& row:file.Events) {
        auto s=sources.find(row.Id);
        bool marked=false;
        for(auto const& e:file.GetExtradata(row.ExtradataIds))
            if(e.key=="fx.animation.group" || e.key=="fx.animation.source" || e.key=="fx.animation.output") marked=true;
        // Never guess the role of broken/unknown metadata or duplicate outputs.
        if(s==sources.end() && (row.Comment || marked)) continue;
        Block b;
        b.source_id=row.Id; b.start_ms=row.Start.GetMilliseconds(); b.end_ms=row.End.GetMilliseconds();
        b.text=row.GetStrippedText(); b.identity="row:"+std::to_string(row.Id);
        if(s!=sources.end()) {
            b.group=s->second.first; b.identity=b.group+":"+s->second.second;
            auto const& g=groups.at(b.group); b.disabled=g.disabled; b.fade=g.fade;
            b.status=g.fade ? (g.disabled ? "Disabled" : "Enabled") : "Read only: "+g.unsupported;
        }
        else b.status="No animation group";
        model.blocks.push_back(std::move(b));
    }
    model.tracks=AssignTracks(model.blocks);
    for(auto const& b:model.blocks) if(!b.valid_time) ++model.invalid_times;
    return model;
}
}
