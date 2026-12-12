// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#include "animation_group.h"
#include "animation_tags.h"
#include "ass_attachment.h"
#include "ass_dialogue.h"
#include "ass_file.h"
#include "ass_info.h"
#include "ass_style.h"
#include "include/aegisub/context.h"
#include "selection_controller.h"
#include "subs_controller.h"
#include "subtitle_project_access.h"
#include <libaegisub/cajun/reader.h>
#include <libaegisub/cajun/writer.h>
#include <libaegisub/sha256.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <random>
#include <sstream>
#include <wx/intl.h>

namespace animation_group {
namespace {
using J = json::UnknownElement;
using O = json::Object;
using A = json::Array;
constexpr auto group_key = "fx.animation.group";
constexpr auto source_key = "fx.animation.source";
constexpr auto output_key = "fx.animation.output";
void Require(bool ok, char const* why) {
    if (!ok) throw std::runtime_error(std::string("Animation group: ") + why);
}
bool OwnedKey(std::string const& key) { return key == group_key || key == source_key || key == output_key; }
J Parse(std::string const& text) { J value; std::istringstream in(text); json::Reader::Read(value, in); return value; }
std::string Dump(J const& value) { std::ostringstream out; agi::JsonWriter::Write(value, out); return out.str(); }
O const& Obj(J const& v) { return static_cast<O const&>(v); }
O& Obj(J& v) { return static_cast<O&>(v); }
A const& Arr(J const& v) { return static_cast<A const&>(v); }
A& Arr(J& v) { return static_cast<A&>(v); }
J const& At(J const& v, char const* key) { return Obj(v).at(key); }
J& At(J& v, char const* key) { return Obj(v).at(key); }
std::string const& Str(J const& v) { return static_cast<json::String const&>(v); }
std::string const& Str(J const& v, char const* key) { return Str(At(v, key)); }
int64_t Int(J const& v) { return static_cast<json::Integer const&>(v); }
double Number(J const& v) {
    try { return static_cast<double>(Int(v)); }
    catch(json::Exception const&) { return static_cast<json::Double const&>(v); }
}
void PropertyValue(J const& property, J const& value) {
    auto type=Str(property,"type");
    Require(type=="integer" || type=="number","unsupported numeric property type");
    double n=type=="integer" ? static_cast<double>(Int(value)) : Number(value);
    auto const& p=Obj(property);
    Require(std::isfinite(n) && (!p.count("minimum") || Number(p.at("minimum"))<=n)
        && (!p.count("maximum") || n<=Number(p.at("maximum"))),"property value out of range");
}
int Time(J const& v) { auto n = Int(v); Require(n >= 0 && n <= INT_MAX, "time outside supported range"); return int(n); }
bool Uuid(std::string const& s) {
    if (s.size() != 36) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (s[i] != '-') return false; }
        else if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    }
    return true;
}
std::string NewId(std::set<std::string>& used) {
    std::random_device random;
    for (;;) {
        std::string id;
        constexpr char digits[] = "0123456789abcdef";
        for (int i = 0; i < 36; ++i) {
            if (i == 8 || i == 13 || i == 18 || i == 23) id += '-';
            else id += digits[random() & 15];
        }
        id[14] = '4'; id[19] = digits[8 + (random() & 3)];
        if (used.insert(id).second) return id;
    }
}
struct Finite final : json::ConstVisitor {
    void Visit(A const& a) override { for (auto const& v : a) v.Accept(*this); }
    void Visit(O const& o) override { for (auto const& [k,v] : o) v.Accept(*this); }
    void Visit(int64_t) override {}
    void Visit(double n) override { Require(std::isfinite(n), "nonfinite JSON number"); }
    void Visit(std::string const&) override {}
    void Visit(bool) override {}
    void Visit(json::Null const&) override {}
};
using Index = std::map<std::string, J const*>;
Index Indexed(J const& root, char const* field, char const* id, bool uuid = false) {
    Index result;
    for (auto const& v : Arr(At(root,field))) {
        auto name = Str(v,id);
        Require(!name.empty() && (!uuid || Uuid(name)), "invalid identity");
        Require(result.emplace(name,&v).second, "duplicate identity");
    }
    return result;
}
std::map<std::string,std::string> Extras(AssFile const& file, AssDialogue const& row) {
    std::map<std::string,std::string> extras;
    for (auto id : row.ExtradataIds.get()) {
        auto entries = file.GetExtradata({id});
        Require(entries.size() == 1, "missing extradata reference");
        auto const& e = entries.front();
        if (!OwnedKey(e.key)) Require(extras.emplace(e.key,e.value).second, "duplicate unrelated metadata key");
    }
    return extras;
}
std::map<std::string,std::string> SnapshotExtras(J const& source) {
    std::map<std::string,std::string> extras;
    for (auto const& v : Arr(At(source,"extradata"))) {
        auto key = Str(v,"key");
        Require(!OwnedKey(key) && extras.emplace(key,Str(v,"value")).second, "invalid source extradata snapshot");
    }
    return extras;
}
// Stable identity is carried by metadata, never by row index or runtime ID.
struct Group {
    J json;
    int version = 0;
    bool disabled = false;
    std::map<std::string,int> sources, outputs;
    std::vector<int> rows;
};
Group Read(AssFile const& file, std::string const& uid) {
    Group g;
    std::vector<std::pair<int,J>> markers;
    int primary_row = 0;
    for (auto const& row : file.Events) {
        int own = 0;
        for (auto const& e : file.GetExtradata(row.ExtradataIds)) {
            if (!OwnedKey(e.key)) continue;
            Require(++own == 1, "row belongs to multiple animation roles");
            auto j = Parse(e.value);
            if (Str(j,"group_uid") != uid) continue;
            auto version = Int(At(j,"version"));
            Require(version == 1 || version == 2, "unsupported version; original data is read-only");
            g.rows.push_back(row.Id);
            if (e.key == group_key) {
                Require(!primary_row, "duplicate primary source / group identity collision");
                primary_row = row.Id;
                g.version = int(version);
                g.json = std::move(j);
            }
            else {
                // Keep the marker kind independently of extension fields in its JSON.
                Obj(j)["_storage_role"] = e.key;
                markers.emplace_back(row.Id,std::move(j));
            }
        }
    }
    Require(primary_row != 0, "primary source missing; recover the group before editing");
    auto const& j = g.json;
    Finite finite; j.Accept(finite);
    Require(Str(j,"schema") == group_key && Uuid(uid), "invalid group schema or identity");
    if (g.version == 2) {
        auto state = Str(j,"state");
        Require(state == "enabled" || state == "disabled", "invalid group state");
        g.disabled = state == "disabled";
    }
    auto sources = Indexed(j,"sources","source_uid",true);
    Require(!sources.empty() && sources.count(Str(j,"primary_source_uid")), "missing primary source snapshot");
    auto instances = Indexed(j,"instances","instance_uid");
    auto layers = Indexed(j,"layers","layer_uid");
    auto units = Indexed(j,"units","uid");
    auto nodes = Indexed(At(At(j,"template"),"base_snapshot"),"nodes","node_id");
    std::map<std::string,Index> properties;
    for(auto const& [id,node]:nodes) {
        auto props=Indexed(*node,"properties","property_id");
        for(auto const& [name,p]:props) PropertyValue(*p,At(*p,"value"));
        properties.emplace(id,std::move(props));
    }
    g.sources.emplace(Str(j,"primary_source_uid"),primary_row);
    for (auto const& [id,s] : sources) {
        auto start = Time(At(*s,"start_ms")), end = Time(At(*s,"end_ms"));
        Require(start < end, "invalid source time interval");
        for (auto key : {"text","style","actor","effect"}) (void)Str(*s,key);
        (void)static_cast<json::Boolean const&>(At(*s,"was_comment"));
        auto layer = Int(At(*s,"layer")); Require(layer >= INT_MIN && layer <= INT_MAX,"invalid source layer");
        auto const& margins = Arr(At(*s,"margins")); Require(margins.size() == 3,"invalid source margins");
        for (auto const& m : margins) { auto n=Int(m); Require(n >= 0 && n <= 9999,"invalid source margin"); }
        if (g.version == 2) (void)SnapshotExtras(*s);
    }
    for (auto const& [id,i] : instances) {
        Require(sources.count(Str(*i,"source_uid")) && nodes.count(Str(*i,"template_node_id")),"invalid instance reference");
        for(auto const& o:Arr(At(*i,"overrides"))) PropertyValue(*properties.at(Str(o,"node_id")).at(Str(o,"property_id")),At(o,"value"));
    }
    for (auto const& [id,l] : layers) Require(instances.count(Str(*l,"instance_uid")) && nodes.count(Str(*l,"template_node_id")),"invalid layer reference");
    for (auto const& [id,u] : units) {
        auto sid = Str(*u,"source_uid"); Require(sources.count(sid),"invalid text unit source");
        auto const& s = *sources.at(sid);
        auto a=Time(At(*u,"start_ms")), z=Time(At(*u,"end_ms"));
        Require(Time(At(s,"start_ms")) <= a && a <= z && z <= Time(At(s,"end_ms")),"invalid text unit time");
        auto const& text = Str(s,"text");
        auto span = [&](J const& v) {
            auto const& bounds=Arr(v); Require(bounds.size()==2,"invalid UTF-8 span");
            auto first=Int(bounds[0]), last=Int(bounds[1]);
            Require(first>=0 && first<=last && uint64_t(last)<=text.size(),"invalid UTF-8 span range");
            for (auto n : {first,last}) Require(uint64_t(n)==text.size() || (static_cast<unsigned char>(text[size_t(n)]) & 0xc0)!=0x80,"span splits a UTF-8 codepoint");
        };
        span(At(*u,"span_utf8"));
        for (auto const& reading : Arr(At(*u,"reading_spans"))) span(At(reading,"span_utf8"));
    }
    for (auto const& k : Arr(At(j,"keyframes"))) {
        Require(layers.count(Str(k,"layer_uid")) && nodes.count(Str(k,"node_id")),"invalid keyframe target");
        auto const& props=properties.at(Str(k,"node_id"));
        Require(props.count(Str(k,"property_id")),"invalid keyframe property");
        PropertyValue(*props.at(Str(k,"property_id")),At(k,"value"));
        auto const& t=At(k,"time"); auto sid=Str(t,"source_uid");
        Require(sources.count(sid),"invalid keyframe source");
        auto offset=Int(At(t,"offset_ms")); Require(offset>=INT_MIN && offset<=INT_MAX,"invalid time offset");
        auto anchor=Str(t,"anchor");
        Require(anchor=="source.start" || anchor=="source.end" || anchor=="unit.start" || anchor=="unit.end","invalid time anchor");
        if (anchor.starts_with("unit.")) Require(units.count(Str(t,"unit_uid")) && Str(*units.at(Str(t,"unit_uid")),"source_uid")==sid,"invalid keyframe unit");
    }
    std::set<std::string> expected;
    auto const& random=At(j,"random"); Require(Str(random,"algorithm")=="pcg32-v1","unsupported random algorithm");
    for(auto [key,limit]:{std::pair{"seed","18446744073709551615"},{"stream","9223372036854775807"}}) {
        auto const& n=Str(random,key); std::string max=limit;
        Require(!n.empty() && (n=="0" || n[0]!='0') && std::all_of(n.begin(),n.end(),[](char c){return c>='0' && c<='9';})
            && (n.size()<max.size() || (n.size()==max.size() && n<=max)),"invalid random seed or stream");
    }
    for(auto const& r:Arr(At(j,"resources"))) {
        auto const& path=Str(r,"relative_path");
        Require(!path.empty() && path[0]!='/' && path.find_first_of("\\:")==std::string::npos,"unsafe resource path");
        std::istringstream parts(path); std::string part;
        while(std::getline(parts,part,'/')) Require(!part.empty() && part!="." && part!="..","unsafe resource path");
        Require(path.back()!='/',"unsafe resource path");
        auto const& hash=Str(r,"sha256");
        Require(hash.size()==64 && std::all_of(hash.begin(),hash.end(),[](char c){return (c>='0' && c<='9') || (c>='a' && c<='f');}),"invalid resource hash");
        (void)static_cast<json::Boolean const&>(At(r,"required"));
    }
    for (auto const& id : Arr(At(At(j,"generation"),"output_uids"))) Require(Uuid(Str(id)) && expected.insert(Str(id)).second,"invalid output identity list");
    Require(!g.disabled || expected.empty(),"disabled group declares visible output");
    for (auto const& [row,m] : markers) {
        Require(Int(At(m,"version")) == g.version,"mixed marker versions");
        auto sid=Str(m,"source_uid"); Require(sources.count(sid),"unresolved marker source");
        if (Str(m,"_storage_role")==source_key) {
            Require(Str(m,"primary_source_uid")==Str(j,"primary_source_uid") && g.sources.emplace(sid,row).second,"duplicate or conflicting source marker");
        }
        else {
            auto iid=Str(m,"instance_uid"), lid=Str(m,"layer_uid"), oid=Str(m,"output_uid");
            Require(expected.count(oid) && g.outputs.emplace(oid,row).second,"duplicate or unowned output");
            Require(instances.count(iid) && layers.count(lid) && Str(*instances.at(iid),"source_uid")==sid && Str(*layers.at(lid),"instance_uid")==iid,"inconsistent output ownership");
        }
    }
    Require(g.sources.size()==sources.size() && g.outputs.size()==expected.size(),"incomplete group; copying or modification refused");
    return g;
}
void SetMarker(AssFile& file, AssDialogue& row, char const* key, J const& j) {
    auto ids=row.ExtradataIds.get();
    for (auto const& e : file.GetExtradata(ids)) if (OwnedKey(e.key)) std::erase(ids,e.id);
    ids.push_back(file.AddExtradata(key,Dump(j)));
    std::sort(ids.begin(),ids.end()); row.ExtradataIds=std::move(ids);
}
void StoreSources(AssFile& file, Group const& g) {
    for (auto& row : file.Events) {
        for (auto const& [id,rid] : g.sources) if (row.Id==rid) {
            if (id==Str(g.json,"primary_source_uid")) SetMarker(file,row,group_key,g.json);
            else {
                J marker=O{};
                for(auto const& e:file.GetExtradata(row.ExtradataIds)) if(e.key==source_key) marker=Parse(e.value);
                auto& m=Obj(marker);
                m["version"]=g.version; m["group_uid"]=Str(g.json,"group_uid");
                m["source_uid"]=id; m["primary_source_uid"]=Str(g.json,"primary_source_uid");
                SetMarker(file,row,source_key,marker);
            }
        }
    }
}
void Migrate(AssFile& file, Group& g) {
    Require(g.version==1,"only the documented v1 to v2 migration is supported");
    Require(!Obj(g.json).count("state"),"v1 has a conflicting state extension");
    for (auto& s : Arr(At(g.json,"sources"))) {
        Require(!Obj(s).count("extradata"),"v1 has a conflicting extradata extension");
        auto id=g.sources.at(Str(s,"source_uid"));
        auto row=std::find_if(file.Events.begin(),file.Events.end(),[&](auto const& r){return r.Id==id;});
        A extras;
        for (auto const& [key,value] : Extras(file,*row)) {
            extras.emplace_back(O{}); Obj(extras.back())["key"]=key; Obj(extras.back())["value"]=value;
        }
        Obj(s)["extradata"]=std::move(extras);
    }
    Obj(g.json)["version"]=2; Obj(g.json)["state"]="enabled"; g.version=2;
    Obj(At(g.json,"generation"))["state"]="dirty";
    Obj(At(g.json,"generation"))["input_sha256"]=std::string(64,'0');
    for (auto& row : file.Events) if (std::any_of(g.outputs.begin(),g.outputs.end(),[&](auto const& p){return p.second==row.Id;})) {
        for (auto const& e : file.GetExtradata(row.ExtradataIds)) if(e.key==output_key) {
            auto m=Parse(e.value); Obj(m)["version"]=2; SetMarker(file,row,output_key,m); break;
        }
    }
    StoreSources(file,g);
}
J FadeTemplate(FadeParameters p) {
    auto t=Parse(R"({"id":"builtin.fade","revision":1,"engine":"ass-tags-v1","base_snapshot":{"nodes":[{"node_id":"sentence.fade","kind":"sentence","properties":[{"property_id":"fade.in_ms","type":"integer","minimum":0,"maximum":600000,"value":200},{"property_id":"fade.out_ms","type":"integer","minimum":0,"maximum":600000,"value":200}]}]}})");
    auto& props=Arr(At(Arr(At(At(t,"base_snapshot"),"nodes"))[0],"properties"));
    Obj(props[0])["value"]=p.in_ms; Obj(props[1])["value"]=p.out_ms;
    return t;
}
void CheckParameters(FadeParameters p) {
    Require(p.in_ms>=0 && p.in_ms<=600000 && p.out_ms>=0 && p.out_ms<=600000,"fade parameters must be integers from 0 to 600000 ms");
}
FadeParameters BuiltinFade(Group const& g) {
    Require(g.version==2,"migrate this v1 group explicitly before editing");
    auto const& j=g.json; auto const& t=At(j,"template");
    Require(Str(t,"id")=="builtin.fade" && Int(At(t,"revision"))==1,"only builtin.fade revision 1 can be generated");
    auto const& props=Arr(At(Arr(At(At(t,"base_snapshot"),"nodes")).at(0),"properties"));
    auto in=Int(At(props.at(0),"value")), out=Int(At(props.at(1),"value"));
    Require(in>=0 && in<=600000 && out>=0 && out<=600000,"invalid builtin fade parameters");
    FadeParameters p{int(in),int(out)};
    Require(Dump(t)==Dump(FadeTemplate(p)),"builtin fade template snapshot was changed or is unsupported");
    Require(Str(At(j,"generation"),"engine_version")=="builtin.fade/1","unsupported builtin fade engine version");
    Require(g.sources.size()==1 && Arr(At(j,"instances")).size()==1 && Arr(At(j,"layers")).size()==1
        && Arr(At(j,"units")).empty() && Arr(At(j,"keyframes")).empty() && Arr(At(j,"resources")).empty(),"unsupported builtin fade structure");
    Require(g.disabled || g.outputs.size()==1,"enabled builtin fade must have one output");
    auto const& i=Arr(At(j,"instances"))[0]; auto const& l=Arr(At(j,"layers"))[0];
    Require(Str(i,"source_uid")==Str(j,"primary_source_uid") && Str(i,"template_node_id")=="sentence.fade"
        && Arr(At(i,"overrides")).empty() && Str(l,"template_node_id")=="sentence.fade"
        && Str(l,"instance_uid")==Str(i,"instance_uid"),"unsupported builtin fade instance");
    Require(!static_cast<json::Boolean const&>(At(Arr(At(j,"sources"))[0],"was_comment")),"builtin fade cannot make a comment visible");
    return p;
}
void CheckSources(AssFile const& file, Group const& g) {
    for(auto const& s:Arr(At(g.json,"sources"))) {
        auto id=g.sources.at(Str(s,"source_uid"));
        auto row=std::find_if(file.Events.begin(),file.Events.end(),[&](auto const& r){return r.Id==id;});
        bool same=row->Text.get()==Str(s,"text") && row->Style.get()==Str(s,"style") && row->Actor.get()==Str(s,"actor")
            && row->Effect.get()==Str(s,"effect") && row->Start.GetMilliseconds()==Time(At(s,"start_ms"))
            && row->End.GetMilliseconds()==Time(At(s,"end_ms")) && row->Layer==Int(At(s,"layer"))
            && row->Comment==(g.disabled ? static_cast<bool>(static_cast<json::Boolean const&>(At(s,"was_comment"))) : true);
        auto const& margins=Arr(At(s,"margins")); for(size_t i=0;i<3;++i) same= same && row->Margin[i]==Int(margins[i]);
        Require(same && Extras(file,*row)==SnapshotExtras(s),"source changed since generation; preserve or resolve edits before regenerating or restoring");
    }
}
void Dirty(Group& g) {
    Obj(At(g.json,"generation"))["state"]="dirty";
    Obj(At(g.json,"generation"))["input_sha256"]=std::string(64,'0');
}
void GenerateFade(AssFile& file, Group& g, std::set<std::string>& used) {
    auto p=BuiltinFade(g); CheckSources(file,g);
    auto source=std::find_if(file.Events.begin(),file.Events.end(),[&](auto const& r){return r.Id==g.sources.begin()->second;});
    auto output=std::make_unique<AssDialogue>(*source);
    StripForPlainCopy(file,*output); output->Comment=false;
    auto const& snapshot=Arr(At(g.json,"sources"))[0];
    output->Start=Time(At(snapshot,"start_ms")); output->End=Time(At(snapshot,"end_ms"));
    int duration=output->End.GetMilliseconds()-output->Start.GetMilliseconds(), in=p.in_ms, out=p.out_ms;
    if(in+out>duration) { in=int(int64_t(duration)*in/(in+out)); out=duration-in; }
    output->Text=animation::WriteFade(source->Text,animation::Fade{255,0,255,0,in,duration-out,duration},duration);
    std::string oid;
    if(!g.outputs.empty()) {
        Require(g.outputs.size()==1,"builtin fade must have one output"); oid=g.outputs.begin()->first;
        auto old=std::find_if(file.Events.begin(),file.Events.end(),[&](auto const& r){return r.Id==g.outputs.begin()->second;});
        output->Id=old->Id;
    }
    else oid=NewId(used);
    J marker=O{}; auto& m=Obj(marker);
    m["version"]=2; m["group_uid"]=Str(g.json,"group_uid"); m["source_uid"]=Str(g.json,"primary_source_uid");
    m["instance_uid"]=Str(Arr(At(g.json,"instances"))[0],"instance_uid");
    m["layer_uid"]=Str(Arr(At(g.json,"layers"))[0],"layer_uid"); m["output_uid"]=oid;
    SetMarker(file,*output,output_key,marker);
    if(!g.outputs.empty()) {
        auto old=std::find_if(file.Events.begin(),file.Events.end(),[&](auto const& r){return r.Id==g.outputs.begin()->second;});
        auto removed=&*old; auto pos=file.Events.erase(old); delete removed; file.Events.insert(pos,*output.release());
    }
    else file.Events.insert(std::next(source),*output.release());
    source->Comment=true; Obj(g.json)["state"]="enabled"; g.disabled=false;
    A outputs; outputs.emplace_back(oid); Obj(At(g.json,"generation"))["output_uids"]=std::move(outputs);
    agi::Sha256 hash; hash.Update("builtin.fade/1\n");
    for(auto key:{"sources","template","instances","layers"}) hash.Update(Dump(At(g.json,key)));
    Obj(At(g.json,"generation"))["state"]="ready";
    Obj(At(g.json,"generation"))["input_sha256"]=hash.HexDigest();
    StoreSources(file,g);
}
std::string CreateFade(AssFile& file, AssDialogue& source, FadeParameters p, std::set<std::string>& used) {
    Require(!source.Comment,"select Dialogue subtitles; comments cannot be animated");
    Require(source.Start.GetMilliseconds()>=0 && source.End.GetMilliseconds()>source.Start.GetMilliseconds(),"source must have a positive duration");
    Group g; g.version=2; g.disabled=true;
    g.json=Parse(R"({"schema":"fx.animation.group","version":2,"state":"disabled","kind":"sentence","sources":[],"instances":[],"layers":[],"units":[],"keyframes":[],"random":{"algorithm":"pcg32-v1","seed":"0","stream":"0"},"resources":[],"generation":{"engine_version":"builtin.fade/1","state":"dirty","input_sha256":"0000000000000000000000000000000000000000000000000000000000000000","output_uids":[]}})");
    auto uid=NewId(used), sid=NewId(used), iid=NewId(used), lid=NewId(used);
    auto& j=Obj(g.json); j["group_uid"]=uid; j["primary_source_uid"]=sid; j["template"]=FadeTemplate(p);
    J s=O{}; auto& snap=Obj(s); snap["source_uid"]=sid; snap["text"]=source.Text.get(); snap["style"]=source.Style.get();
    snap["actor"]=source.Actor.get(); snap["effect"]=source.Effect.get(); snap["was_comment"]=source.Comment;
    snap["start_ms"]=source.Start.GetMilliseconds(); snap["end_ms"]=source.End.GetMilliseconds(); snap["layer"]=source.Layer;
    A margins; for(auto n:source.Margin) margins.emplace_back(n); snap["margins"]=std::move(margins);
    A extras; for(auto const& [key,value]:Extras(file,source)) { extras.emplace_back(O{}); Obj(extras.back())["key"]=key; Obj(extras.back())["value"]=value; }
    snap["extradata"]=std::move(extras); Arr(At(g.json,"sources")).push_back(std::move(s)); g.sources.emplace(sid,source.Id);
    J i=O{}; Obj(i)["instance_uid"]=iid; Obj(i)["source_uid"]=sid; Obj(i)["template_node_id"]="sentence.fade"; Obj(i)["overrides"]=A{};
    Arr(At(g.json,"instances")).push_back(std::move(i));
    J l=O{}; Obj(l)["layer_uid"]=lid; Obj(l)["instance_uid"]=iid; Obj(l)["template_node_id"]="sentence.fade";
    Arr(At(g.json,"layers")).push_back(std::move(l));
    GenerateFade(file,g,used); return uid;
}
void Disable(AssFile& file, Group& g) {
    if(Str(At(g.json,"template"),"id")=="builtin.fade") { (void)BuiltinFade(g); CheckSources(file,g); }
    for (auto const& s : Arr(At(g.json,"sources"))) {
        auto id=g.sources.at(Str(s,"source_uid"));
        auto row=std::find_if(file.Events.begin(),file.Events.end(),[&](auto const& r){return r.Id==id;});
        Require(Extras(file,*row)==SnapshotExtras(s),"source metadata changed since migration; preserve or resolve it before restoring");
        row->Text=Str(s,"text"); row->Start=Time(At(s,"start_ms")); row->End=Time(At(s,"end_ms"));
        row->Style=Str(s,"style"); row->Actor=Str(s,"actor"); row->Effect=Str(s,"effect");
        row->Comment=static_cast<json::Boolean const&>(At(s,"was_comment")); row->Layer=int(Int(At(s,"layer")));
        auto const& margins=Arr(At(s,"margins")); for(size_t i=0;i<3;++i) row->Margin[i]=int(Int(margins[i]));
    }
    std::set<int> output_rows; for(auto const& [id,row]:g.outputs) output_rows.insert(row);
    file.Events.remove_and_dispose_if([&](auto const& row){return output_rows.count(row.Id);},[](auto* row){delete row;});
    Obj(At(g.json,"generation"))["output_uids"]=A{};
    Obj(g.json)["state"]="disabled"; g.disabled=true; g.outputs.clear();
    Dirty(g);
    StoreSources(file,g);
}
using RemapIds=std::map<std::pair<std::string,std::string>,std::string>;
std::string const& Mapped(RemapIds const& ids, char const* domain, std::string const& id) { return ids.at({domain,id}); }
void Remap(J& j, RemapIds const& ids) {
    auto replace=[&](J& o,char const* key,char const* domain){At(o,key)=Mapped(ids,domain,Str(o,key));};
    replace(j,"group_uid","group"); replace(j,"primary_source_uid","sources");
    for(auto& s:Arr(At(j,"sources"))) replace(s,"source_uid","sources");
    for(auto& i:Arr(At(j,"instances"))) { replace(i,"instance_uid","instances"); replace(i,"source_uid","sources"); }
    for(auto& l:Arr(At(j,"layers"))) { replace(l,"layer_uid","layers"); replace(l,"instance_uid","instances"); }
    for(auto& u:Arr(At(j,"units"))) { replace(u,"uid","units"); replace(u,"source_uid","sources"); }
    for(auto& k:Arr(At(j,"keyframes"))) {
        replace(k,"layer_uid","layers"); auto& t=At(k,"time"); replace(t,"source_uid","sources");
        if(Str(t,"anchor").starts_with("unit.")) replace(t,"unit_uid","units");
    }
    for(auto& id:Arr(At(At(j,"generation"),"output_uids"))) id=Mapped(ids,"outputs",Str(id));
}
std::string Duplicate(AssFile& file, Group& g, std::set<int>& selection, std::set<std::string>& used) {
    RemapIds ids;
    auto add=[&](char const* domain,std::string const& id){ Require(ids.emplace(std::pair{std::string(domain),id},NewId(used)).second,"duplicate identity in domain"); };
    add("group",Str(g.json,"group_uid"));
    for(auto fields : {std::pair{"sources","source_uid"},{"instances","instance_uid"},{"layers","layer_uid"},{"units","uid"}})
        for(auto const& v:Arr(At(g.json,fields.first))) add(fields.first,Str(v,fields.second));
    for(auto const& v:Arr(At(At(g.json,"generation"),"output_uids"))) add("outputs",Str(v));
    auto old_uid=Str(g.json,"group_uid");
    Remap(g.json,ids);
    Obj(At(g.json,"generation"))["state"]="dirty";
    Obj(At(g.json,"generation"))["input_sha256"]=std::string(64,'0');
    std::set<int> members(g.rows.begin(),g.rows.end());
    auto last=file.Events.begin();
    std::vector<std::unique_ptr<AssDialogue>> copies;
    for(auto it=file.Events.begin();it!=file.Events.end();++it) if(members.count(it->Id)) {
        last=it;
        auto copy=std::make_unique<AssDialogue>(*it); // fresh runtime identity as well
        for(auto const& e:file.GetExtradata(it->ExtradataIds)) if(OwnedKey(e.key)) {
            if(e.key==group_key) SetMarker(file,*copy,group_key,g.json);
            else {
                auto m=Parse(e.value);
                At(m,"group_uid")=Mapped(ids,"group",Str(m,"group_uid"));
                At(m,"source_uid")=Mapped(ids,"sources",Str(m,"source_uid"));
                if(e.key==source_key) At(m,"primary_source_uid")=Mapped(ids,"sources",Str(m,"primary_source_uid"));
                else for(auto [key,domain]:{std::pair{"output_uid","outputs"},{"instance_uid","instances"},{"layer_uid","layers"}}) At(m,key)=Mapped(ids,domain,Str(m,key));
                SetMarker(file,*copy,e.key.c_str(),m);
            }
        }
        selection.insert(copy->Id); copies.push_back(std::move(copy));
    }
    auto pos=std::next(last);
    for(auto& copy:copies) file.Events.insert(pos,*copy.release());
    return Mapped(ids,"group",old_uid);
}
}

std::string GroupForRow(AssFile const& file, AssDialogue const& row) {
    std::string group;
    for(auto const& e:file.GetExtradata(row.ExtradataIds)) if(OwnedKey(e.key)) {
        Require(group.empty(),"multiple animation roles on row"); group=Str(Parse(e.value),"group_uid");
    }
    return group;
}
void StripForPlainCopy(AssFile const& file, AssDialogue& row) {
    auto ids=row.ExtradataIds.get();
    for(auto const& e:file.GetExtradata(ids)) if(OwnedKey(e.key)) std::erase(ids,e.id);
    row.ExtradataIds=std::move(ids);
}
void Validate(AssFile const& file, std::string const& group) { (void)Read(file,group); }
View Inspect(AssFile const& file, std::string const& uid) {
    auto g=Read(file,uid);
    View view;
    view.disabled=g.disabled; view.version=g.version;
    view.preset=Str(At(g.json,"template"),"id"); view.sources=g.sources;
    for(auto const& row:file.Events) for(auto const& e:file.GetExtradata(row.ExtradataIds)) if(e.key==output_key) {
        auto marker=Parse(e.value);
        if(Str(marker,"group_uid")==uid)
            view.output_sources.emplace(row.Id,g.sources.at(Str(marker,"source_uid")));
    }
    try { view.fade=BuiltinFade(g); }
    catch(std::exception const& e) { view.unsupported=e.what(); }
    return view;
}
void RestoreDisabledTiming(AssFile& file) {
    std::vector<std::string> restore_groups;
    for(auto const& row:file.Events) for(auto const& e:file.GetExtradata(row.ExtradataIds)) if(e.key==group_key) {
        try {
            auto j=Parse(e.value);
            if(Int(At(j,"version"))==2 && (Str(j,"state")=="disabled" || Str(At(j,"template"),"id")=="builtin.fade")) restore_groups.push_back(Str(j,"group_uid"));
        } catch(std::exception const&) { /* Preserve opaque/broken metadata on load. */ }
    }
    for(auto const& uid:restore_groups) {
        try {
            auto g=Read(file,uid);
            std::vector<std::pair<AssDialogue*,J const*>> restore;
            for(auto const& s:Arr(At(g.json,"sources"))) {
                auto id=g.sources.at(Str(s,"source_uid"));
                auto row=std::find_if(file.Events.begin(),file.Events.end(),[&](auto const& r){return r.Id==id;});
                auto expected=AssDialogue(static_cast<AssDialogueBase const&>(*row));
                expected.Start=Time(At(s,"start_ms")); expected.End=Time(At(s,"end_ms"));
                Require(row->Start.GetAssFormatted()==expected.Start.GetAssFormatted() && row->End.GetAssFormatted()==expected.End.GetAssFormatted(),"source timing was edited externally");
                // Only recover sub-centisecond precision. Never overwrite external edits.
                restore.emplace_back(&*row,&s);
            }
            for(auto const& [row,s]:restore) { row->Start=Time(At(*s,"start_ms")); row->End=Time(At(*s,"end_ms")); }
        } catch(std::exception const&) { /* All-or-nothing recovery for this group. */ }
    }
}

Plan Prepare(agi::Context* c, Operation operation, std::set<int> const& selected, FadeParameters parameters) {
    Plan plan{c->subsController->BeginLuaTransaction(),{},{},0,{}};
    auto& work=plan.transaction.Work();
    AssFile candidate(work);
    auto original=work.Events.begin();
    for(auto& row:candidate.Events) row.Id=(original++)->Id;
    std::set<std::string> groups,used;
    std::set<int> found;
    std::vector<AssDialogue*> ordinary;
    for(auto const& row:candidate.Events) {
        auto uid=GroupForRow(candidate,row);
        if(!uid.empty()) used.insert(uid);
        if(selected.count(row.Id)) {
            found.insert(row.Id);
            if(operation==Operation::Generate) Require(uid.empty(),"apply a preset only to ordinary subtitles; use regenerate for existing groups");
            else { Require(!uid.empty(),"selection includes ordinary subtitles"); groups.insert(uid); }
        }
    }
    Require(found==selected && !found.empty(),"select subtitle rows");
    bool changed=false;
    if(operation==Operation::Generate) {
        CheckParameters(parameters);
        for(auto& row:candidate.Events) if(selected.count(row.Id)) ordinary.push_back(&row);
        for(auto row:ordinary) { auto uid=CreateFade(candidate,*row,parameters,used); plan.groups.push_back(uid); groups.insert(uid); }
        changed=true;
    }
    // ponytail: scan per group for these infrequent edits; add an index if
    // measured whole-song batches need it.
    for(auto const& uid:groups) {
        if(operation==Operation::Generate) continue;
        auto g=Read(candidate,uid);
        if(operation==Operation::Migrate) {
            if(g.version==2) continue;
            Migrate(candidate,g); plan.groups.push_back(uid); changed=true;
        }
        else {
            Require(g.version==2,"migrate this v1 group explicitly before editing");
            if(operation==Operation::Disable) {
                if(g.disabled) continue;
                Disable(candidate,g); plan.groups.push_back(uid); changed=true;
            }
            else if(operation==Operation::Regenerate || operation==Operation::Enable) {
                (void)BuiltinFade(g);
                if(operation==Operation::Enable && !g.disabled) { CheckSources(candidate,g); continue; }
                Require(operation!=Operation::Regenerate || !g.disabled,"group is disabled; use Enable Animation Group");
                GenerateFade(candidate,g,used); plan.groups.push_back(uid); changed=true;
            }
            else {
                for(auto row:g.rows) Require(selected.count(row),"select every source and output row to copy the complete group");
                // Reserve all source/output/local IDs in this document before generating new ones.
                for(auto const& row:candidate.Events) for(auto const& e:candidate.GetExtradata(row.ExtradataIds)) if(e.key==group_key) {
                    auto j=Parse(e.value);
                    for(auto fields:{std::pair{"sources","source_uid"},{"instances","instance_uid"},{"layers","layer_uid"},{"units","uid"}})
                        for(auto const& v:Arr(At(j,fields.first))) used.insert(Str(v,fields.second));
                    for(auto const& v:Arr(At(At(j,"generation"),"output_uids"))) used.insert(Str(v));
                }
                plan.groups.push_back(Duplicate(candidate,g,plan.selection,used)); changed=true;
            }
        }
    }
    for(auto const& uid:plan.groups) Validate(candidate,uid);
    if(!changed) { plan.selection=plan.transaction.SelectedIDs(); plan.active=plan.transaction.ActiveID(); return plan; }
    // Only append immutable metadata, as required by the native publisher.
    work.Extradata=std::move(candidate.Extradata); work.next_extradata_id=candidate.next_extradata_id;
    LuaSubtitleResult::Step step;
    switch(operation) {
        case Operation::Disable: step.description=_("disable animation groups"); break;
        case Operation::Duplicate: step.description=_("duplicate animation groups"); break;
        case Operation::Generate: step.description=_("apply fade preset"); break;
        case Operation::Regenerate: step.description=_("regenerate animation groups"); break;
        case Operation::Enable: step.description=_("enable animation groups"); break;
        default: step.description=_("migrate animation groups");
    }
    step.type=AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_FULL | AssFile::COMMIT_EXTRADATA;
    for(size_t i=0;i<work.Info.size();++i) step.lines.push_back(nullptr);
    for(auto const& s:work.Styles) step.lines.push_back(&s);
    std::map<int,AssDialogue const*> originals; for(auto const& row:work.Events) originals.emplace(row.Id,&row);
    std::set<int> remaining;
    for(auto const& row:candidate.Events) {
        remaining.insert(row.Id);
        auto old=originals.find(row.Id);
        if(old!=originals.end() && old->second->GetEntryData()==row.GetEntryData()
            && old->second->Start.GetMilliseconds()==row.Start.GetMilliseconds()
            && old->second->End.GetMilliseconds()==row.End.GetMilliseconds()) step.lines.push_back(old->second);
        else {
            auto copy=std::make_unique<AssDialogue>(static_cast<AssDialogueBase const&>(row));
            step.lines.push_back(copy.get()); plan.result.pool.push_back(std::move(copy));
        }
    }
    if(operation!=Operation::Duplicate) {
        for(auto id:plan.transaction.SelectedIDs()) if(remaining.count(id)) plan.selection.insert(id);
        if(plan.selection.empty()) for(auto const& row:candidate.Events) if(groups.count(GroupForRow(candidate,row))) plan.selection.insert(row.Id);
    }
    plan.active=plan.selection.count(plan.transaction.ActiveID()) ? plan.transaction.ActiveID() : (plan.selection.empty()?0:*plan.selection.begin());
    plan.result.final_lines=step.lines; plan.result.steps.push_back(std::move(step));
    return plan;
}
void Publish(agi::Context* c, Plan&& plan) {
    auto publication=c->subsController->PrepareLuaPublication(std::move(plan.transaction),std::move(plan.result));
    c->subsController->PublishLua(std::move(publication),std::move(plan.selection),plan.active);
}
void ApplySelected(agi::Context* c, Operation operation) {
    auto plan=Prepare(c,operation,c->selectionController->SelectedIDs());
    Publish(c,std::move(plan));
}
}
