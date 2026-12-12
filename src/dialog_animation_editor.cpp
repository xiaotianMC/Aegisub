// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#include "dialog_animation_editor.h"
#include "dialog_detached_video.h"
#include "dialog_manager.h"
#include "include/aegisub/context.h"
#include "project.h"
#include "selection_controller.h"
#include "subtitle_project_access.h"
#include "video_box.h"
#include "video_controller.h"
#include "video_display.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <wx/button.h>
#include <wx/dcbuffer.h>
#include <wx/scrolwin.h>
#include <wx/scrolbar.h>
#include <wx/sizer.h>
#include <wx/slider.h>
#include <wx/splitter.h>
#include <wx/stattext.h>
#include <wx/app.h>
#include <wx/display.h>
#include <wx/weakref.h>

namespace {
wxColour const panel_colour(43,43,43), text_colour(213,213,213), dim_colour(155,155,155);
void PanelStyle(wxWindow* w) { w->SetBackgroundColour(panel_colour); w->SetForegroundColour(text_colour); }
wxStaticText* Label(wxWindow* parent,wxString const& text) {
    auto label=new wxStaticText(parent,wxID_ANY,text); label->SetForegroundColour(text_colour); return label;
}
wxString Time(int ms) { return wxString::Format("%02d:%02d:%02d.%03d",ms/3600000,ms/60000%60,ms/1000%60,ms%1000); }
}

// A member guard is destroyed even when construction of VideoBox or later UI
// controls throws. Parent shutdown and normal close use this same restoration.
struct DialogAnimationEditor::PreviewLease {
    agi::Context* c;
    wxWeakRef<VideoDisplay> old_display;
    wxWeakRef<wxWindow> old_slider;
    wxWeakRef<VideoDisplay> installed_display;
    bool restored=false;
    explicit PreviewLease(agi::Context* c):c(c),old_display(c->videoDisplay),old_slider(c->videoSlider) {
        if(old_display) old_display->Unload();
    }
    void Restore() noexcept {
        if(restored) return;
        restored=true;
        // Before VideoBox returns, c->videoDisplay may name a constructor
        // which failed. Only touch the weak display installed after success.
        try { if(installed_display) installed_display->Unload(); } catch(...) { }
        c->videoDisplay=old_display.get(); c->videoSlider=old_slider.get();
        try { if(old_display && c->project->VideoProvider()) c->videoController->JumpToFrame(c->videoController->GetFrameN()); } catch(...) { }
    }
    ~PreviewLease() { Restore(); }
};

class AnimationEditorTimeline final : public wxScrolledWindow {
    DialogAnimationEditor* editor;
    wxScrollBar* horizontal;
    int origin=0, zoom=100;
    struct Hit { wxRect rect; int source; };
    std::vector<Hit> hits;
    int LabelWidth() const { return std::clamp(GetClientSize().x*532/1916,FromDIP(180),FromDIP(532)); }
    int RowHeight() const { return FromDIP(20); }
    int HeaderHeight() const { return FromDIP(30); }
    int EndTime() const {
        int end=5000;
        for(auto const& b:editor->TimelineModel().blocks) if(b.valid_time) end=std::max(end,b.end_ms);
        return end;
    }
    double Scale() const { return double(std::max(1,GetClientSize().x-LabelWidth()))/EndTime()*zoom/100.; }
    int X(int ms) const { return LabelWidth()+int(std::clamp((double(ms)-origin)*Scale(),-1000000.,1000000.)); }
    void Paint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this); PrepareDC(dc);
        dc.SetBackground(wxBrush(panel_colour)); dc.Clear(); hits.clear();
        auto font=GetFont(); font.SetPixelSize(wxSize(0,FromDIP(11))); dc.SetFont(font); dc.SetTextForeground(text_colour);
        int width=GetClientSize().x,label=LabelWidth(),row=RowHeight(),header=HeaderHeight();
        int top=0,sy=0; GetViewStart(&top,&sy); int scroll_y=sy*RowHeight();
        dc.SetPen(wxPen(wxColour(64,64,64)));
        int y=header;
        auto const& model=editor->TimelineModel();
        for(int track=0;track<model.tracks;++track) {
            dc.SetBrush(wxBrush(track%2 ? wxColour(48,48,48) : wxColour(45,45,45)));
            dc.DrawRectangle(0,y,width,row);
            dc.DrawText(wxString::Format("Subtitle track %d",track+1),FromDIP(10),y+FromDIP(3));
            dc.SetClippingRegion(label,y,std::max(1,width-label),row);
            for(auto const& b:model.blocks) if(b.track==track) {
                int left=X(b.start_ms),right=std::max(left+FromDIP(3),X(b.end_ms));
                if(right<label || left>width) continue;
                wxRect rect(std::max(label,left),y+1,std::max(1,std::min(width,right)-std::max(label,left)),row-2);
                bool selected=b.source_id==editor->SelectedSourceID();
                dc.SetBrush(wxBrush(selected ? wxColour(88,129,171) : b.disabled ? wxColour(87,87,87) : wxColour(72,99,123)));
                dc.SetPen(wxPen(selected ? wxColour(150,194,235) : wxColour(110,127,140)));
                dc.DrawRectangle(rect);
                dc.SetTextForeground(text_colour);
                dc.DrawText(dc.GetTextExtent(wxString::FromUTF8(b.text)).x<rect.width-6 ? wxString::FromUTF8(b.text)
                    : wxControl::Ellipsize(wxString::FromUTF8(b.text),dc,wxELLIPSIZE_END,std::max(1,rect.width-6)),rect.x+3,rect.y+2);
                hits.push_back({rect,b.source_id});
            }
            dc.DestroyClippingRegion(); y+=row;
            auto active=std::find_if(model.blocks.begin(),model.blocks.end(),[&](auto const& b){return b.track==track && b.source_id==editor->ExpandedSourceID();});
            if(active!=model.blocks.end()) {
                dc.SetPen(wxPen(wxColour(61,61,61))); dc.SetBrush(wxBrush(wxColour(36,36,36)));
                dc.DrawRectangle(0,y,width,row*3);
                dc.SetTextForeground(text_colour);
                dc.DrawText(wxControl::Ellipsize(wxString::FromUTF8(active->text),dc,wxELLIPSIZE_END,label-FromDIP(20)),FromDIP(18),y+3);
                dc.SetTextForeground(dim_colour);
                dc.DrawText("Animation parameters (read only)",FromDIP(18),y+row+3);
                auto state=active->fade ? wxString::Format("Fade in  %d ms     Fade out  %d ms",active->fade->in_ms,active->fade->out_ms) : wxString::FromUTF8(active->status);
                dc.DrawText(wxControl::Ellipsize(state,dc,wxELLIPSIZE_END,std::max(1,width-label-12)),label+6,y+row+3);
                dc.DrawText(Time(active->start_ms)+"  -  "+Time(active->end_ms),label+6,y+3);
                y+=row*3;
            }
        }
        if(model.blocks.empty()) { dc.SetTextForeground(dim_colour); dc.DrawText("No subtitle blocks",FromDIP(12),header+FromDIP(12)); }
        // Ruler stays visible while the tracks scroll vertically.
        dc.SetPen(wxPen(wxColour(65,65,65))); dc.SetBrush(wxBrush(wxColour(35,35,35)));
        dc.DrawRectangle(0,scroll_y,width,header);
        dc.SetTextForeground(dim_colour); dc.DrawText("SUBTITLE ANIMATION",FromDIP(10),scroll_y+FromDIP(8));
        dc.SetClippingRegion(label,scroll_y,std::max(1,width-label),header);
        double target=100./Scale(),power=std::pow(10.,std::floor(std::log10(std::max(1.,target))));
        int step=int(std::clamp(std::ceil(target/power)*power,1.,double(INT_MAX)));
        int64_t visible_end=std::min<int64_t>(INT_MAX,int64_t(origin)+int64_t((width-label)/Scale()));
        for(int64_t t=(int64_t(origin)/step+1)*step;t<=visible_end;t+=step) {
            int x=X(int(t)); dc.DrawLine(x,scroll_y+header-6,x,scroll_y+header);
            dc.DrawText(Time(int(t)),x+3,scroll_y+FromDIP(6));
        }
        dc.DestroyClippingRegion();
        int playhead=X(editor->CurrentTime());
        if(playhead>=label && playhead<width) {
            dc.SetPen(wxPen(wxColour(226,182,77),FromDIP(1))); dc.DrawLine(playhead,scroll_y,playhead,std::max(y,scroll_y+GetClientSize().y));
        }
        dc.SetPen(wxPen(wxColour(75,75,75))); dc.DrawLine(label,scroll_y,label,scroll_y+GetClientSize().y);
    }
public:
    AnimationEditorTimeline(wxWindow* parent,DialogAnimationEditor* editor,wxScrollBar* horizontal)
    : wxScrolledWindow(parent,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxVSCROLL|wxWANTS_CHARS),editor(editor),horizontal(horizontal) {
        SetName("animation_timeline"); SetBackgroundStyle(wxBG_STYLE_PAINT); PanelStyle(this);
        SetScrollRate(0,RowHeight());
        Bind(wxEVT_PAINT,&AnimationEditorTimeline::Paint,this);
        Bind(wxEVT_SIZE,[this](wxSizeEvent& e){Update(); e.Skip();});
        Bind(wxEVT_LEFT_DOWN,[this](wxMouseEvent& e){
            SetFocus(); int x,y; CalcUnscrolledPosition(e.GetX(),e.GetY(),&x,&y);
            if(e.GetY()>=HeaderHeight()) for(auto const& hit:hits) if(hit.rect.Contains(x,y)) { this->editor->SelectBlock(hit.source); return; }
            if(e.GetX()>=LabelWidth()) this->editor->Seek(int(std::clamp(origin+(e.GetX()-LabelWidth())/Scale(),0.,double(INT_MAX))));
        });
        Bind(wxEVT_MOTION,[this](wxMouseEvent& e){
            if(e.GetY()<HeaderHeight()) { UnsetToolTip(); return; }
            int x,y; CalcUnscrolledPosition(e.GetX(),e.GetY(),&x,&y);
            for(auto const& hit:hits) if(hit.rect.Contains(x,y)) {
                for(auto const& b:this->editor->TimelineModel().blocks) if(b.source_id==hit.source)
                    SetToolTip(wxString::FromUTF8(b.text)+"\n"+Time(b.start_ms)+" - "+Time(b.end_ms));
                return;
            }
            UnsetToolTip();
        });
        Bind(wxEVT_KEY_DOWN,[this](wxKeyEvent& e){
            auto const& blocks=this->editor->TimelineModel().blocks;
            auto i=std::find_if(blocks.begin(),blocks.end(),[&](auto const& b){return b.source_id==this->editor->SelectedSourceID();});
            if((e.GetKeyCode()==WXK_RETURN || e.GetKeyCode()==WXK_SPACE) && i!=blocks.end()) { this->editor->SelectBlock(i->source_id); return; }
            if((e.GetKeyCode()==WXK_DOWN || e.GetKeyCode()==WXK_UP) && !blocks.empty()) {
                int index=i==blocks.end() ? 0 : int(i-blocks.begin())+(e.GetKeyCode()==WXK_DOWN ? 1 : -1);
                this->editor->SelectBlock(blocks[std::clamp(index,0,int(blocks.size())-1)].source_id); return;
            }
            e.Skip();
        });
        horizontal->Bind(wxEVT_SCROLL_TOP,[this](wxScrollEvent& e){origin=e.GetPosition(); Refresh();});
        horizontal->Bind(wxEVT_SCROLL_BOTTOM,[this](wxScrollEvent& e){origin=e.GetPosition(); Refresh();});
        for(auto type:{wxEVT_SCROLL_LINEUP,wxEVT_SCROLL_LINEDOWN,wxEVT_SCROLL_PAGEUP,wxEVT_SCROLL_PAGEDOWN,wxEVT_SCROLL_THUMBTRACK,wxEVT_SCROLL_THUMBRELEASE})
            horizontal->Bind(type,[this](wxScrollEvent& e){origin=e.GetPosition(); Refresh();});
    }
    void Update() {
        int rows=editor->TimelineModel().tracks+(editor->ExpandedSourceID() ? 3 : 0);
        SetVirtualSize(GetClientSize().x,HeaderHeight()+RowHeight()*std::max(2,rows));
        int visible=std::max(1,int(std::min(double(INT_MAX),(GetClientSize().x-LabelWidth())/Scale())));
        int total=std::max(visible,EndTime()); origin=std::clamp(origin,0,std::max(0,total-visible));
        horizontal->SetScrollbar(origin,visible,total,visible,true); Refresh();
    }
    void SetZoom(int value) { zoom=value; Update(); }
    void Reveal(animation_timeline::Block const& block) {
        if(block.start_ms<origin || X(block.start_ms)>GetClientSize().x-FromDIP(30)) origin=block.start_ms;
        int y=HeaderHeight()+block.track*RowHeight();
        int sx,sy; GetViewStart(&sx,&sy);
        if(y<sy*RowHeight() || y>sy*RowHeight()+GetClientSize().y-RowHeight()) Scroll(0,std::max(0,y/RowHeight()-1));
        Update();
    }
};

DialogAnimationEditor::DialogAnimationEditor(agi::Context* c)
: wxDialog(c->parent,wxID_ANY,"Subtitle Animation Editor",wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE|wxRESIZE_BORDER|wxMAXIMIZE_BOX)
, context(c) {
    SetName("animation_editor");
    if(c->dialog && c->dialog->Get<DialogDetachedVideo>())
        throw std::runtime_error("Close the detached video window before opening the animation editor.");
    {
        auto available=c->subtitleEditGate.TryBeginComparison();
        if(!available) throw std::runtime_error("Finish the active edit, comparison or recovery before opening the animation editor.");
    }
    PanelStyle(this); SetMinSize(FromDIP(wxSize(800,560)));
    auto desired=FromDIP(wxSize(1440,900));
    int display=wxDisplay::GetFromWindow(c->parent);
    if(display==wxNOT_FOUND && wxDisplay::GetCount()) display=0;
    if(display!=wxNOT_FOUND) { auto available=wxDisplay(display).GetClientArea().GetSize(); desired.x=std::min(desired.x,available.x); desired.y=std::min(desired.y,available.y); }
    SetSize(desired);
    preview=std::make_unique<PreviewLease>(c);
    auto body=new wxBoxSizer(wxVERTICAL);
    auto split=new wxSplitterWindow(this,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxSP_LIVE_UPDATE|wxSP_NOBORDER);
    split->SetName("animation_main_split"); split->SetMinimumPaneSize(FromDIP(180));
    auto top=new wxPanel(split); PanelStyle(top); auto top_layout=new wxBoxSizer(wxHORIZONTAL);
    auto effects=new wxPanel(top); PanelStyle(effects); effects->SetMinSize(FromDIP(wxSize(240,100)));
    auto effect_layout=new wxBoxSizer(wxVERTICAL);
    effect_layout->Add(Label(effects,"EFFECT CONTROLS"),0,wxALL,FromDIP(10));
    details=Label(effects,""); details->SetName("animation_effect_details");
    details->SetMinSize(wxSize(1,1));
    effect_layout->Add(details,1,wxALL|wxEXPAND,FromDIP(10)); effects->SetSizer(effect_layout);
    auto composition=new wxPanel(top); PanelStyle(composition); auto composition_layout=new wxBoxSizer(wxVERTICAL);
    composition_layout->Add(Label(composition,"COMPOSITION"),0,wxALL,FromDIP(8));
    media_status=Label(composition,""); media_status->SetName("animation_media_status");
    composition_layout->Add(media_status,0,wxLEFT|wxRIGHT|wxBOTTOM,FromDIP(8));
    video_box=new VideoBox(composition,true,c); video_box->SetName("animation_video_preview");
    preview->installed_display=c->videoDisplay;
    video_box->SetMinSize(FromDIP(wxSize(200,120))); c->videoDisplay->SetMinSize(wxSize(1,1));
    composition_layout->Add(video_box,1,wxEXPAND); composition->SetSizer(composition_layout);
    auto presets=new wxPanel(top); PanelStyle(presets); presets->SetMinSize(FromDIP(wxSize(210,100)));
    auto preset_layout=new wxBoxSizer(wxVERTICAL);
    preset_layout->Add(Label(presets,"EFFECTS & PRESETS"),0,wxALL,FromDIP(10));
    preset_layout->Add(Label(presets,"Basic fade  /  builtin.fade"),0,wxALL,FromDIP(10));
    auto button=[&](wxString const& name,wxString const& label,animation_group::Operation op) {
        auto b=new wxButton(presets,wxID_ANY,label); b->SetName(name);
        preset_layout->Add(b,0,wxEXPAND|wxLEFT|wxRIGHT|wxBOTTOM,FromDIP(8));
        b->Bind(wxEVT_BUTTON,[this,op](wxCommandEvent&){
            try { RunOperation(op); } catch(std::exception const& e) { summary->SetLabel(wxString::FromUTF8(e.what())); }
            catch(agi::Exception const& e) { summary->SetLabel(wxString::FromUTF8(e.GetMessage())); }
        }); return b;
    };
    generate=button("animation_generate","Generate basic fade",animation_group::Operation::Generate);
    regenerate=button("animation_regenerate","Regenerate",animation_group::Operation::Regenerate);
    disable=button("animation_disable","Disable group",animation_group::Operation::Disable);
    enable=button("animation_enable","Enable group",animation_group::Operation::Enable);
    preset_layout->AddStretchSpacer();
    auto play=new wxButton(presets,wxID_ANY,"Play / Stop"); play->SetName("animation_play");
    play->Enable(c->project->VideoProvider()!=nullptr);
    play->Bind(wxEVT_BUTTON,[c](wxCommandEvent&){if(c->videoController->IsPlaying()) c->videoController->Stop(); else c->videoController->Play();});
    preset_layout->Add(play,0,wxALL|wxEXPAND,FromDIP(8)); presets->SetSizer(preset_layout);
    top_layout->Add(effects,0,wxEXPAND); top_layout->Add(composition,1,wxEXPAND|wxLEFT|wxRIGHT,FromDIP(2)); top_layout->Add(presets,0,wxEXPAND); top->SetSizer(top_layout);
    auto bottom=new wxPanel(split); PanelStyle(bottom); auto bottom_layout=new wxBoxSizer(wxVERTICAL);
    auto controls=new wxBoxSizer(wxHORIZONTAL); time_label=Label(bottom,Time(0)); time_label->SetName("animation_current_time");
    controls->Add(time_label,0,wxALL|wxALIGN_CENTER_VERTICAL,FromDIP(7)); controls->AddStretchSpacer();
    controls->Add(Label(bottom,"Timeline zoom"),0,wxALL|wxALIGN_CENTER_VERTICAL,FromDIP(7));
    auto zoom=new wxSlider(bottom,wxID_ANY,100,100,800,wxDefaultPosition,FromDIP(wxSize(150,24))); zoom->SetName("animation_timeline_zoom"); controls->Add(zoom,0,wxALIGN_CENTER_VERTICAL);
    auto horizontal=new wxScrollBar(bottom,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxSB_HORIZONTAL); horizontal->SetName("animation_timeline_scroll");
    timeline=new AnimationEditorTimeline(bottom,this,horizontal);
    zoom->Bind(wxEVT_SLIDER,[this,zoom](wxCommandEvent&){timeline->SetZoom(zoom->GetValue());});
    bottom_layout->Add(controls,0,wxEXPAND); bottom_layout->Add(timeline,1,wxEXPAND); bottom_layout->Add(horizontal,0,wxEXPAND); bottom->SetSizer(bottom_layout);
    split->SplitHorizontally(top,bottom,std::max(FromDIP(180),GetClientSize().y-FromDIP(343+40))); split->SetSashGravity(1.0);
    body->Add(split,1,wxEXPAND);
    auto footer=new wxBoxSizer(wxHORIZONTAL); summary=Label(this,""); summary->SetName("animation_status"); footer->Add(summary,1,wxALL|wxALIGN_CENTER_VERTICAL,FromDIP(7));
    auto close=new wxButton(this,wxID_CANCEL,"Close"); footer->Add(close,0,wxALL,FromDIP(5)); body->Add(footer,0,wxEXPAND); SetSizer(body);
    // SplitHorizontally ran before the splitter had its final layout size.
    // Initialize once here; sash gravity then preserves the bottom pane when
    // the window resizes, and the user remains free to drag the divider.
    Layout();
    split->SetSashPosition(std::max(FromDIP(180),split->GetClientSize().y-FromDIP(343)));
    auto life=std::weak_ptr<void const>(model_observer_lifetime);
    connections.push_back(c->subtitleAccess->Read().AddCommitListener("animation_editor.commit",
        [this](int type,AssDialogue const*,SubtitleModelRebindTicket ticket){ RefreshModel(type!=AssFile::COMMIT_NEW); if(ticket.Current()) ticket.Acknowledge(ticket.Revision()); },life));
    connections.push_back(c->selectionController->AddActiveLineListener("animation_editor.active",
        [this](SubtitleModelRebindTicket ticket){if(!changing_selection) FollowSelection(); if(ticket.Current()) ticket.Acknowledge(ticket.Revision());},life));
    connections.push_back(c->videoController->AddSeekListener([this](int frame){
        current_ms=context->videoController->TimeAtFrame(frame,agi::vfr::EXACT);
        time_label->SetLabel(Time(current_ms)); timeline->Refresh();
    }));
    connections.push_back(c->project->AddVideoProviderListener([this,play](AsyncVideoProvider*){UpdateMedia(); play->Enable(context->project->VideoProvider()!=nullptr);}));
    Bind(wxEVT_CLOSE_WINDOW,&DialogAnimationEditor::OnClose,this);
    Bind(wxEVT_BUTTON,[this](wxCommandEvent&){Close();},wxID_CANCEL);
    RefreshModel(); UpdateMedia();
    current_ms=c->project->VideoProvider() ? c->videoController->TimeAtFrame(c->videoController->GetFrameN(),agi::vfr::EXACT) : 0;
    time_label->SetLabel(Time(current_ms));
    // Last: a failed constructor must never leave a parent callback to this.
    if(c->parent) c->parent->Bind(wxEVT_CLOSE_WINDOW,&DialogAnimationEditor::OnParentClose,this);
}
DialogAnimationEditor::~DialogAnimationEditor() {
    if(context->parent) context->parent->Unbind(wxEVT_CLOSE_WINDOW,&DialogAnimationEditor::OnParentClose,this);
    connections.clear(); model_observer_lifetime.reset();
    context->videoController->Stop(); preview->Restore();
    if(parent_close_requested) {
        wxWeakRef<wxWindow> parent(context->parent); bool force=*parent_close_requested;
        wxTheApp->CallAfter([parent,force]{if(parent) parent->Close(force);});
    }
}
void DialogAnimationEditor::OnParentClose(wxCloseEvent& event) {
    // FrameMain destroys its dialog manager during close. Unwind the modal
    // stack and unregister this dialog before replaying that close request.
    // ShowModal() calls Show() before entering its modal loop. A parent close
    // during Show must hide this dialog too, instead of entering that loop.
    parent_close_requested=!event.CanVeto();
    if(event.CanVeto()) event.Veto();
    Close();
}
void DialogAnimationEditor::OnClose(wxCloseEvent&) {
    context->videoController->Stop(); preview->Restore();
    if(IsModal()) EndModal(wxID_CLOSE); else Hide();
}
void DialogAnimationEditor::UpdateMedia() {
    bool video=context->project->VideoProvider()!=nullptr;
    media_status->SetLabel(video ? "Real video preview" : "No video loaded - subtitle selection and timeline remain available");
    video_box->Show(video); Layout();
}
void DialogAnimationEditor::RefreshModel(bool follow_selection) {
    bool was_expanded=expanded!=0;
    model=animation_timeline::Build(context->subtitleAccess->Read());
    auto old=std::find_if(model.blocks.begin(),model.blocks.end(),[&](auto const& b){return b.identity==selected_identity;});
    selected=old==model.blocks.end() ? model.SourceForRow(selected) : old->source_id;
    // COMMIT_NEW arrives before the owner's selection installation. Never read
    // that old selection; the following controlled active notification catches up.
    if(!selected && follow_selection) selected=model.SourceForRow(context->selectionController->ActiveID());
    expanded=was_expanded ? selected : 0;
    if(selected) {
        auto i=std::find_if(model.blocks.begin(),model.blocks.end(),[&](auto const& b){return b.source_id==selected;}); selected_identity=i->identity;
    } else selected_identity.clear();
    timeline->Update(); UpdateDetails();
    summary->SetLabel(wxString::Format("%zu subtitles  /  %d tracks  /  %d invalid time ranges  /  %d unreadable groups skipped",
        model.blocks.size(),model.tracks,model.invalid_times,model.unreadable_groups));
}
void DialogAnimationEditor::FollowSelection() {
    int source=model.SourceForRow(context->selectionController->ActiveID());
    if(source==selected) return;
    selected=source; if(expanded) expanded=source;
    auto b=std::find_if(model.blocks.begin(),model.blocks.end(),[&](auto const& b){return b.source_id==source;});
    selected_identity=b==model.blocks.end() ? "" : b->identity;
    if(b!=model.blocks.end()) timeline->Reveal(*b);
    timeline->Update(); UpdateDetails();
}
bool DialogAnimationEditor::SelectBlock(int id) {
    auto b=std::find_if(model.blocks.begin(),model.blocks.end(),[&](auto const& b){return b.source_id==id;});
    if(b==model.blocks.end()) return false;
    // Selection notifications may replace the model: copy values before calling out.
    auto start=b->start_ms; selected_identity=b->identity;
    expanded=selected==id && expanded==id ? 0 : id; selected=id;
    changing_selection=true;
    try { context->selectionController->SetSelectionAndActiveIDs({id},id,false); }
    catch(...) { changing_selection=false; throw; }
    changing_selection=false;
    Seek(std::max(0,start));
    timeline->Update();
    b=std::find_if(model.blocks.begin(),model.blocks.end(),[&](auto const& b){return b.source_id==id;});
    if(b!=model.blocks.end()) timeline->Reveal(*b);
    UpdateDetails(); return true;
}
void DialogAnimationEditor::Seek(int ms) {
    current_ms=std::max(0,ms);
    if(context->project->VideoProvider()) {
        context->videoController->JumpToTime(current_ms);
        current_ms=context->videoController->TimeAtFrame(context->videoController->GetFrameN(),agi::vfr::EXACT);
    }
    time_label->SetLabel(Time(current_ms)); timeline->Refresh();
}
void DialogAnimationEditor::UpdateDetails() {
    auto b=std::find_if(model.blocks.begin(),model.blocks.end(),[&](auto const& b){return b.source_id==selected;});
    bool found=b!=model.blocks.end(),group=found && !b->group.empty(),supported=group && b->fade.has_value();
    generate->Enable(found && !group && b->valid_time); regenerate->Enable(supported && !b->disabled);
    disable->Enable(supported && !b->disabled); enable->Enable(supported && b->disabled);
    if(!found) { details->SetLabel("Select a subtitle block.\n\nClick again to collapse.\nArrow keys browse subtitles."); return; }
    wxString text=wxString::FromUTF8(b->text)+"\n\n"+Time(b->start_ms)+" - "+Time(b->end_ms)+"\n\n"+wxString::FromUTF8(b->status);
    text+="\n\nParameters (read only)";
    if(b->fade) text+=wxString::Format("\nFade in: %d ms\nFade out: %d ms",b->fade->in_ms,b->fade->out_ms);
    else if(!group) text+="\nNew basic fade: 200 / 200 ms";
    if(group) text+="\n\nGroup\n"+wxString::FromUTF8(b->group.substr(0,18))+"...";
    if(!b->valid_time) text+="\n\nInvalid time range: no timeline block.";
    details->SetLabel(text); details->Wrap(FromDIP(220));
    details->SetToolTip(group ? wxString::FromUTF8(b->group) : wxString());
}
void DialogAnimationEditor::RunOperation(animation_group::Operation operation) {
    if(!selected) throw std::runtime_error("Select a subtitle first.");
    // An external grid selection may name the generated output. Operations
    // target the source block, so their history/selection must capture that
    // source too: disabling the group removes its output from the document.
    int source=selected;
    context->selectionController->SetSelectionAndActiveIDs({source},source,false);
    // Prepare enforces compare/writer/revision gates; Publish is one undo step.
    auto plan=animation_group::Prepare(context,operation,{source});
    animation_group::Publish(context,std::move(plan));
    RefreshModel();
}
