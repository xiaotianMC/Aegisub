// SPDX-License-Identifier: ISC
#include "workbench_ui.h"
#include "theme.h"
#include "options.h"
#include "compat.h"
#include "libresrc/libresrc.h"
#include <libaegisub/exception.h>
#include <wx/access.h>
#include <wx/dcbuffer.h>
#include <wx/dcgraph.h>
#include <wx/dialog.h>
#include <wx/display.h>
#include <wx/bmpbndl.h>
#include <wx/image.h>
#include <wx/checkbox.h>
#include <wx/radiobut.h>
#include <wx/textctrl.h>
#include <wx/popupwin.h>
#include <wx/simplebook.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/vlbox.h>
#include <wx/settings.h>
#include <wx/weakref.h>
#include <algorithm>
#include <memory>
#include <tuple>

namespace workbench::ui {
int Preference(char const* name,int fallback){try{return config::opt?static_cast<int>(config::opt->Get(name)->GetInt()):fallback;}catch(agi::Exception const&){return fallback;}catch(std::exception const&){return fallback;}}
Palette Colours() {
    Palette result=theme::IsDark()?Palette{{31,32,35},{39,40,44},{47,49,54},{42,44,48},{245,246,248},{169,174,184},{67,69,75},{96,205,255},{0,26,48},{43,62,74},{108,203,95},{252,225,0},{255,153,164}}:Palette{{240,243,249},{249,250,253},{255,255,255},{246,247,251},{26,27,30},{93,97,107},{226,228,234},{0,95,184},{255,255,255},{232,242,251},{15,123,15},{157,93,0},{196,43,28}};
    static wxColour light[]={{0,95,184},{107,79,187},{14,122,83},{180,83,9}},dark[]={{96,205,255},{182,156,255},{91,209,162},{245,185,91}};
    int accent=std::clamp(Preference("Workbench/Appearance/Accent",0),0,3);result.accent=theme::IsDark()?dark[accent]:light[accent];result.soft=theme::Mix(result.card,result.accent,theme::IsDark()?0.13:0.08);return result;
}
void RefreshStyle(wxWindow* window) {
        auto p = Colours();
        std::function<void(wxWindow*,wxColour)> paint = [&](wxWindow* node, wxColour background) {
            if(auto card=dynamic_cast<Card*>(node)) background=card->IsLayer()?p.layer:p.card;
            else if(dynamic_cast<List*>(node)||dynamic_cast<TextInput*>(node)) background=p.card;
            else if(node->GetName()=="workbench-home"||node->GetName()=="workbench-sidebar") background=p.mica;
            node->SetBackgroundColour(background);node->SetForegroundColour(p.text);
            auto font=node->GetFont();if(font.IsOk()&&font.GetPointSize()<10){font.SetPointSize(10);node->SetFont(font);}
            for(auto child:node->GetChildren())paint(child,background);
            if(auto list=dynamic_cast<List*>(node))list->Reflow();
            node->Refresh();
        };
        paint(window,p.layer);window->Layout();
}
void Style(wxWindow* window) {
    auto apply=[window]{RefreshStyle(window);};apply();
    auto connection = std::make_shared<agi::signal::Connection>(theme::AddChangeListener(apply));
    window->Bind(wxEVT_DESTROY, [window, connection](wxWindowDestroyEvent& e) { if (e.GetEventObject() == window) connection->Disconnect(); e.Skip(); });
}
void Heading(wxWindow* window, int points) { auto font=window->GetFont(); font.SetPointSize(points); font.SetWeight(wxFONTWEIGHT_SEMIBOLD); window->SetFont(font); }
namespace {
#if wxUSE_ACCESSIBILITY
class ButtonAccessibility final : public wxAccessible {
public:
    explicit ButtonAccessibility(wxWindow* window) : wxAccessible(window) {}
    wxAccStatus GetRole(int child, wxAccRole* role) override { if(child) return wxACC_NOT_IMPLEMENTED; if(auto check=dynamic_cast<CheckBox*>(GetWindow()))*role=check->IsRadio()?wxROLE_SYSTEM_RADIOBUTTON:wxROLE_SYSTEM_CHECKBUTTON;else *role=dynamic_cast<Choice*>(GetWindow())?wxROLE_SYSTEM_COMBOBOX:wxROLE_SYSTEM_PUSHBUTTON; return wxACC_OK; }
    wxAccStatus GetName(int child, wxString* name) override { if(child) return wxACC_NOT_IMPLEMENTED; *name=GetWindow()->GetLabel(); return wxACC_OK; }
    wxAccStatus GetState(int child, long* state) override { if(child) return wxACC_NOT_IMPLEMENTED; *state=wxACC_STATE_SYSTEM_FOCUSABLE; if(!GetWindow()->IsEnabled())*state|=wxACC_STATE_SYSTEM_UNAVAILABLE; if(GetWindow()->HasFocus())*state|=wxACC_STATE_SYSTEM_FOCUSED; if(auto check=dynamic_cast<CheckBox*>(GetWindow());check&&check->GetValue())*state|=wxACC_STATE_SYSTEM_CHECKED; return wxACC_OK; }
    wxAccStatus GetDefaultAction(int child, wxString* action) override { if(child) return wxACC_NOT_IMPLEMENTED; *action=_("Press"); return wxACC_OK; }
    wxAccStatus DoDefaultAction(int child) override { if(child) return wxACC_NOT_IMPLEMENTED; auto window=GetWindow(); window->CallAfter([window]{ if(window->IsEnabled()){wxCommandEvent e(wxEVT_BUTTON,window->GetId());e.SetEventObject(window);window->GetEventHandler()->ProcessEvent(e);} }); return wxACC_OK; }
};
class ListAccessibility final : public wxAccessible {
    List& list;
public:
    explicit ListAccessibility(List& window):wxAccessible(&window),list(window){}
    wxAccStatus GetChildCount(int* count) override {*count=static_cast<int>(list.GetItemCount());return wxACC_OK;}
    wxAccStatus GetName(int child,wxString* name) override {if(child<0||child>list.GetItemCount())return wxACC_INVALID_ARG;*name=child?list.GetItemText(child-1):list.GetName();return wxACC_OK;}
    wxAccStatus GetRole(int child,wxAccRole* role) override {*role=child?wxROLE_SYSTEM_LISTITEM:wxROLE_SYSTEM_LIST;return wxACC_OK;}
    wxAccStatus GetState(int child,long* state) override {*state=wxACC_STATE_SYSTEM_FOCUSABLE;if(!list.IsEnabled())*state|=wxACC_STATE_SYSTEM_UNAVAILABLE;if(child){*state|=wxACC_STATE_SYSTEM_SELECTABLE;for(long i=list.GetFirstSelected();i!=-1;i=list.GetNextSelected(i))if(i==child-1)*state|=wxACC_STATE_SYSTEM_SELECTED;}return wxACC_OK;}
    wxAccStatus GetDefaultAction(int child,wxString* action) override {if(child<1||child>list.GetItemCount())return wxACC_NOT_IMPLEMENTED;*action=_("Open");return wxACC_OK;}
    wxAccStatus DoDefaultAction(int child) override {if(child<1||child>list.GetItemCount()||!list.IsEnabled())return wxACC_INVALID_ARG;list.Select(child-1);wxListEvent e(wxEVT_LIST_ITEM_ACTIVATED,list.GetId());e.SetEventObject(&list);e.SetIndex(child-1);list.ProcessWindowEvent(e);return wxACC_OK;}
};
#endif
void Text(wxDC& dc, wxString const& value, wxRect const& rect, wxColour const& colour, wxFont const& font) {
    if(rect.width <= 0) return;
    dc.SetTextForeground(colour);dc.SetFont(font);
    dc.DrawLabel(wxControl::Ellipsize(value,dc,wxELLIPSIZE_END,rect.width),rect,wxALIGN_LEFT|wxALIGN_CENTER_VERTICAL);
}
wxColour StatusColour(std::string const& state, Palette const& p) {
    if(state=="done"||state=="succeeded"||state=="registered")return p.green;
    if(state=="review"||state=="awaiting_assignment")return p.amber;
    if(state=="failed"||state=="needs_attention"||state=="unknown")return p.red;
    if(state=="doing"||state=="running"||state=="queued"||state=="archiving"||state=="registering")return p.accent;
    return p.dim;
}
}
Button::Button(wxWindow* parent, wxWindowID id, wxString const& label, wxPoint const& pos, wxSize const& size, long style, wxValidator const& validator, wxString const& name)
: wxControl(parent,id,pos,size,style|wxBORDER_NONE|wxFULL_REPAINT_ON_RESIZE,validator,name) {
    wxControl::SetLabel(label);SetBackgroundStyle(wxBG_STYLE_PAINT);SetMinSize(FromDIP(wxSize(-1,32)));
#if wxUSE_ACCESSIBILITY
    SetAccessible(new ButtonAccessibility(this));
#endif
    Bind(wxEVT_PAINT,&Button::Paint,this);
    Bind(wxEVT_ENTER_WINDOW,[this](wxMouseEvent&){hovered=true;Refresh();});
    Bind(wxEVT_LEAVE_WINDOW,[this](wxMouseEvent&){hovered=false;Refresh();});
    Bind(wxEVT_LEFT_DOWN,[this](wxMouseEvent&){if(!IsEnabled())return;SetFocus();pressed=true;CaptureMouse();Refresh();});
    Bind(wxEVT_LEFT_UP,[this](wxMouseEvent& e){bool fire=pressed&&GetClientRect().Contains(e.GetPosition());pressed=false;if(HasCapture())ReleaseMouse();Refresh();if(fire)Activate();});
    Bind(wxEVT_MOUSE_CAPTURE_LOST,[this](wxMouseCaptureLostEvent&){pressed=false;Refresh();});
    Bind(wxEVT_KEY_DOWN,[this](wxKeyEvent& e){if(e.GetKeyCode()==WXK_SPACE||e.GetKeyCode()==WXK_RETURN){if(!pressed){pressed=true;Refresh();}}else e.Skip();});
    Bind(wxEVT_KEY_UP,[this](wxKeyEvent& e){if((e.GetKeyCode()==WXK_SPACE||e.GetKeyCode()==WXK_RETURN)&&pressed){pressed=false;Refresh();Activate();}else e.Skip();});
    Bind(wxEVT_SET_FOCUS,[this](wxFocusEvent& e){Refresh();e.Skip();});Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e){pressed=false;Refresh();e.Skip();});
}
wxSize Button::DoGetBestSize() const { auto extent=GetTextExtent(GetLabel());return {extent.x+FromDIP(glyph.empty()?26:50),FromDIP(tone==Tone::Navigation?36:32)}; }
void Button::SetLabel(wxString const& label){wxControl::SetLabel(label);InvalidateBestSize();Refresh();}
void Button::SetTone(Tone value){tone=value;InvalidateBestSize();Refresh();}
void Button::SetActive(bool value){active=value;Refresh();}
void Button::SetGlyph(wxString const& value){glyph=value;glyph_bitmap=wxNullBitmap;InvalidateBestSize();Refresh();}
void Button::DrawGlyph(wxDC& dc, wxRect const& box, wxColour const& ink) {
    int pixels=FromDIP(20);
    if(!glyph_bitmap.IsOk() || glyph_pixels!=pixels || glyph_colour!=ink) {
        auto name=from_wx(glyph);
        auto body=libresrc_modern_icon(name);
        if(name=="projects") body="<rect x='3' y='3' width='7' height='7' rx='1'/><rect x='14' y='3' width='7' height='7' rx='1'/><rect x='3' y='14' width='7' height='7' rx='1'/><rect x='14' y='14' width='7' height='7' rx='1'/>";
        if(name=="back") body="<path d='M19 12H5M12 19L5 12L12 5'/>";
        if(!body) return;
        auto bitmap=libresrc_modern_bundle(body,20).GetBitmapFor(this);
        auto image=bitmap.ConvertToImage();
        image.SetRGB(wxRect(wxPoint(0,0),image.GetSize()),ink.Red(),ink.Green(),ink.Blue());
        glyph_bitmap=wxBitmap(image);glyph_bitmap.SetScaleFactor(bitmap.GetScaleFactor());
        glyph_pixels=pixels;glyph_colour=ink;
    }
    dc.DrawBitmap(glyph_bitmap,box.x+(box.width-pixels)/2,box.y+(box.height-pixels)/2,true);
}
bool Button::Enable(bool value){bool changed=wxControl::Enable(value);Refresh();return changed;}
void Button::Activate(){if(!IsEnabled())return;wxCommandEvent e(wxEVT_BUTTON,GetId());e.SetEventObject(this);ProcessWindowEvent(e);}
void Button::Paint(wxPaintEvent&){
    wxAutoBufferedPaintDC raw(this);wxGCDC dc(raw);auto p=Colours();auto rect=GetClientRect();
    dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));dc.Clear();
    bool plain=tone==Tone::Subtle||tone==Tone::Navigation||tone==Tone::Tab;
    auto bg=plain?GetParent()->GetBackgroundColour():p.card;auto fg=p.text;
    if(tone==Tone::Primary){bg=p.accent;fg=p.accent_text;}
    else if(active)bg=p.soft;
    else if(hovered||pressed)bg=theme::Mix(bg,p.text,pressed?0.10:0.055);
    if(!IsEnabled())fg=theme::Mix(fg,bg,0.55);
    dc.SetPen(plain?*wxTRANSPARENT_PEN:wxPen(active?p.accent:p.stroke));dc.SetBrush(wxBrush(bg));
    dc.DrawRoundedRectangle(rect.Deflate(1),FromDIP(tone==Tone::Chip?15:std::clamp(Preference("Workbench/Appearance/Radius",8)*3/5,3,8)));
    if(tone==Tone::Navigation&&active){dc.SetPen(*wxTRANSPARENT_PEN);dc.SetBrush(wxBrush(p.accent));dc.DrawRoundedRectangle(0,rect.height/2-FromDIP(8),FromDIP(3),FromDIP(16),FromDIP(2));}
    if(tone==Tone::Tab&&active){dc.SetPen(wxPen(p.accent,FromDIP(3)));dc.DrawLine(FromDIP(9),rect.height-2,rect.width-FromDIP(9),rect.height-2);}
    auto font=GetFont();if(active||tone==Tone::Primary)font.SetWeight(wxFONTWEIGHT_SEMIBOLD);
    if(tone==Tone::Navigation){auto area=rect;area.Deflate(FromDIP(12),0);bool compact=!glyph.empty()&&rect.width<FromDIP(100);if(!glyph.empty()){DrawGlyph(dc,compact?rect:wxRect(area.x,area.y,FromDIP(24),area.height),IsEnabled()&&active?p.accent:fg);area.x+=FromDIP(32);area.width-=FromDIP(32);}if(!compact)Text(dc,GetLabel(),area,fg,font);}
    else{auto label=glyph.empty()?GetLabel():glyph+"  "+GetLabel();dc.SetFont(font);dc.SetTextForeground(fg);dc.DrawLabel(wxControl::Ellipsize(label,dc,wxELLIPSIZE_END,std::max(0,rect.width-FromDIP(16))),rect,wxALIGN_CENTER);}
    if(HasFocus()){dc.SetBrush(*wxTRANSPARENT_BRUSH);dc.SetPen(wxPen(p.accent,FromDIP(2)));auto focus=GetClientRect();focus.Deflate(2);dc.DrawRoundedRectangle(focus,FromDIP(4));}
}
namespace {
class Flyout final : public wxPopupTransientWindow {
public:
    Flyout(wxWindow* anchor,std::vector<Action> actions):wxPopupTransientWindow(anchor,wxBORDER_NONE){
        SetBackgroundColour(Colours().card);auto sizer=new wxBoxSizer(wxVERTICAL);sizer->SetMinSize(FromDIP(wxSize(180,-1)));wxWindow* first=nullptr;
        wxWindow* host=this;
        if(actions.size()>12){auto scroll=new wxScrolledWindow(this,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxVSCROLL|wxBORDER_NONE);scroll->SetBackgroundColour(Colours().card);scroll->SetScrollRate(0,FromDIP(36));host=scroll;}
        SetName("workbench-flyout");
        for(auto& action:actions){auto button=new Button(host,wxID_ANY,action.label);button->SetName(action.name);button->SetTone(Tone::Navigation);button->Enable(action.enabled);if(!first&&action.enabled)first=button;
            button->Bind(wxEVT_BUTTON,[this,fn=std::move(action.run)](wxCommandEvent&){SetName("workbench-flyout-closing");Dismiss();CallAfter([this,fn]{Destroy();if(fn)fn();});});sizer->Add(button,0,wxEXPAND|wxALL,FromDIP(3));}
        Bind(wxEVT_CHAR_HOOK,[this,host](wxKeyEvent& e){if(e.GetKeyCode()==WXK_ESCAPE){SetName("workbench-flyout-closing");Dismiss();Destroy();return;}if(e.GetKeyCode()==WXK_UP||e.GetKeyCode()==WXK_DOWN){std::vector<wxWindow*> buttons;for(auto child:host->GetChildren())if(child->IsEnabled())buttons.push_back(child);if(buttons.empty())return;auto current=std::find(buttons.begin(),buttons.end(),wxWindow::FindFocus());int index=current==buttons.end()?0:static_cast<int>(current-buttons.begin());index=(index+(e.GetKeyCode()==WXK_DOWN?1:-1)+static_cast<int>(buttons.size()))%static_cast<int>(buttons.size());buttons[index]->SetFocus();}else e.Skip();});
        if(host!=this){auto size=sizer->GetMinSize();host->SetSizer(sizer);host->SetMinSize({size.x+FromDIP(20),FromDIP(480)});auto outer=new wxBoxSizer(wxVERTICAL);outer->Add(host,1,wxEXPAND);SetSizerAndFit(outer);static_cast<wxScrolledWindow*>(host)->FitInside();}else SetSizerAndFit(sizer);
        auto trigger=anchor->GetScreenRect();auto size=GetSize();int display=wxDisplay::GetFromWindow(anchor);
        auto bounds=wxDisplay(display==wxNOT_FOUND?0:display).GetClientArea();int gap=FromDIP(4);
        int x=trigger.x,y=trigger.GetBottom()+1+gap;
        if(x+size.x>bounds.GetRight()+1)x=trigger.GetRight()+1-size.x;
        if(y+size.y>bounds.GetBottom()+1)y=trigger.y-gap-size.y;
        x=std::clamp(x,bounds.x,std::max(bounds.x,bounds.GetRight()+1-size.x));
        y=std::clamp(y,bounds.y,std::max(bounds.y,bounds.GetBottom()+1-size.y));
        Move(x,y,wxSIZE_NO_ADJUSTMENTS);Popup(first);
    }
    void OnDismiss() override { Destroy(); }
};
}
void Menu(wxWindow* anchor,std::vector<Action> actions){if(!actions.empty())new Flyout(anchor,std::move(actions));}
Choice::Choice(wxWindow* parent,wxWindowID id):Button(parent,id,wxEmptyString){
    Bind(wxEVT_BUTTON,[this](wxCommandEvent&){std::vector<Action> actions;for(size_t i=0;i<values.size();++i)actions.push_back({values[i],[this,i]{SetSelection(static_cast<int>(i));wxCommandEvent e(wxEVT_CHOICE,GetId());e.SetEventObject(this);e.SetInt(selection);ProcessWindowEvent(e);}});Menu(this,std::move(actions));});
    Bind(wxEVT_KEY_DOWN,[this](wxKeyEvent& e){if((e.GetKeyCode()==WXK_DOWN||e.GetKeyCode()==WXK_UP)&&!e.AltDown()&&!values.empty()){SetSelection(selection==wxNOT_FOUND?(e.GetKeyCode()==WXK_DOWN?0:static_cast<int>(values.size())-1):(selection+(e.GetKeyCode()==WXK_DOWN?1:-1)+static_cast<int>(values.size()))%static_cast<int>(values.size()));wxCommandEvent changed(wxEVT_CHOICE,GetId());changed.SetEventObject(this);changed.SetInt(selection);ProcessWindowEvent(changed);}else if(e.GetKeyCode()==WXK_F4||(e.GetKeyCode()==WXK_DOWN&&e.AltDown())){wxCommandEvent open(wxEVT_BUTTON,GetId());open.SetEventObject(this);ProcessWindowEvent(open);}else e.Skip();});
}
int Choice::Append(wxString const& value){values.Add(value);InvalidateBestSize();return static_cast<int>(values.size()-1);}
void Choice::SetSelection(int index){selection=index>=0&&static_cast<size_t>(index)<values.size()?index:wxNOT_FOUND;SetLabel(GetStringSelection()+"  ⌄");}
wxString Choice::GetStringSelection() const{return selection==wxNOT_FOUND?wxString():values[selection];}
CheckBox::CheckBox(wxWindow* parent,wxWindowID id,wxString const& text,wxPoint const& pos,wxSize const& size,long style,wxValidator const& validator,wxString const& name,bool round)
 :Button(parent,id,text,pos,size,style,validator,name),radio(round){
    Bind(wxEVT_BUTTON,[this](wxCommandEvent&){SetValue(radio?true:!checked);wxCommandEvent e(radio?wxEVT_RADIOBUTTON:wxEVT_CHECKBOX,GetId());e.SetEventObject(this);e.SetInt(checked);ProcessWindowEvent(e);});
    Bind(wxEVT_PAINT,[this](wxPaintEvent&){wxAutoBufferedPaintDC raw(this);wxGCDC dc(raw);auto p=Colours();dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));dc.Clear();int size=FromDIP(16),x=FromDIP(4),y=(GetClientSize().y-size)/2;dc.SetPen(wxPen(checked?p.accent:p.dim));dc.SetBrush(wxBrush(checked?p.accent:p.card));if(radio)dc.DrawCircle(x+size/2,y+size/2,size/2);else dc.DrawRoundedRectangle(x,y,size,size,FromDIP(3));if(checked){dc.SetPen(wxPen(p.accent_text,FromDIP(2)));if(radio){dc.SetBrush(wxBrush(p.accent_text));dc.DrawCircle(x+size/2,y+size/2,FromDIP(3));}else{dc.DrawLine(x+FromDIP(3),y+FromDIP(8),x+FromDIP(7),y+FromDIP(12));dc.DrawLine(x+FromDIP(7),y+FromDIP(12),x+FromDIP(13),y+FromDIP(4));}}Text(dc,GetLabel(),{FromDIP(28),0,GetClientSize().x-FromDIP(30),GetClientSize().y},IsEnabled()?p.text:p.dim,GetFont());if(HasFocus()){dc.SetBrush(*wxTRANSPARENT_BRUSH);dc.SetPen(wxPen(p.accent));dc.DrawRoundedRectangle(GetClientRect().Deflate(1),FromDIP(4));}});
}
wxSize CheckBox::DoGetBestSize() const{return {GetTextExtent(GetLabel()).x+FromDIP(36),FromDIP(32)};}
void CheckBox::SetValue(bool value){if(radio&&value)for(auto child:GetParent()->GetChildren())if(auto check=dynamic_cast<CheckBox*>(child);check&&check!=this&&check->radio){check->checked=false;check->Refresh();}checked=value;Refresh();}
DialogButtonSizer::DialogButtonSizer(wxDialog* dialog,long flags):wxBoxSizer(wxHORIZONTAL){
    AddStretchSpacer();
    for(auto [flag,id,label]:{std::tuple{wxCANCEL,wxID_CANCEL,_("Cancel")},std::tuple{wxCLOSE,wxID_CLOSE,_("Close")},std::tuple{wxOK,wxID_OK,_("OK")}}){
        if(!(flags&flag))continue;auto button=new Button(dialog,id,label);if(id==wxID_OK){affirmative=button;button->SetTone(Tone::Primary);}Add(button,0,wxLEFT,dialog->FromDIP(8));
        button->Bind(wxEVT_BUTTON,[dialog,id](wxCommandEvent&){if(id==wxID_OK&&(!dialog->Validate()||!dialog->TransferDataFromWindow()))return;if(dialog->IsModal())dialog->EndModal(id);else dialog->Close();});
    }
    dialog->Bind(wxEVT_CHAR_HOOK,[dialog,flags](wxKeyEvent& e){auto text=dynamic_cast<wxTextCtrl*>(wxWindow::FindFocus());if(e.GetKeyCode()==WXK_RETURN&&(flags&wxOK)&&!(text&&(text->GetWindowStyle()&wxTE_MULTILINE))){auto button=dialog->FindWindow(wxID_OK);if(button&&button->IsEnabled()){wxCommandEvent click(wxEVT_BUTTON,wxID_OK);click.SetEventObject(button);button->ProcessWindowEvent(click);}}else e.Skip();});
}
DialogButtonSizer* DialogButtons(wxDialog* dialog,long flags){auto result=new DialogButtonSizer(dialog,flags);Style(dialog);return result;}
TextInput::TextInput(wxWindow* parent,wxWindowID id,wxString const& value,wxPoint const& pos,wxSize const& size,long style,wxValidator const& validator,wxString const& name)
 :wxPanel(parent,id,pos,size,wxBORDER_NONE|wxTAB_TRAVERSAL|wxFULL_REPAINT_ON_RESIZE,name){
    SetBackgroundStyle(wxBG_STYLE_PAINT);editor=new wxTextCtrl(this,wxID_ANY,value,wxDefaultPosition,wxDefaultSize,(style&~wxBORDER_MASK)|wxBORDER_NONE,validator);editor->SetBackgroundColour(Colours().card);SetMinSize({size.x==wxDefaultCoord?FromDIP(180):size.x,size.y==wxDefaultCoord?FromDIP(style&wxTE_MULTILINE?72:32):size.y});
    Bind(wxEVT_SIZE,[this](wxSizeEvent& e){int left=FromDIP(searching?30:10),top=FromDIP(6);auto size=GetClientSize();editor->SetSize(left,top,std::max(0,size.x-left-FromDIP(10)),std::max(0,size.y-top*2));e.Skip();});
    editor->Bind(wxEVT_SET_FOCUS,[this](wxFocusEvent& e){Refresh();e.Skip();});editor->Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e){Refresh();e.Skip();});
    Bind(wxEVT_PAINT,[this](wxPaintEvent&){wxAutoBufferedPaintDC raw(this);wxGCDC dc(raw);auto p=Colours();dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));dc.Clear();dc.SetPen(wxPen(p.stroke));dc.SetBrush(wxBrush(p.card));auto rect=GetClientRect().Deflate(1);dc.DrawRoundedRectangle(rect,FromDIP(5));if(searching){int x=FromDIP(16),y=GetClientSize().y/2;dc.SetPen(wxPen(p.dim));dc.SetBrush(*wxTRANSPARENT_BRUSH);dc.DrawCircle(x-2,y-2,FromDIP(5));dc.DrawLine(x+2,y+2,x+FromDIP(7),y+FromDIP(7));}if(editor->HasFocus()){dc.SetPen(wxPen(p.accent,FromDIP(2)));dc.DrawLine(rect.x+FromDIP(4),rect.GetBottom(),rect.GetRight()-FromDIP(4),rect.GetBottom());}});
}
wxSize TextInput::DoGetBestSize() const{return FromDIP(wxSize(180,32));}
wxString TextInput::GetValue() const{return editor->GetValue();}
void TextInput::SetValue(wxString const& value){editor->SetValue(value);}
void TextInput::ChangeValue(wxString const& value){editor->ChangeValue(value);}
void TextInput::SetHint(wxString const& hint){editor->SetHint(hint);}
void TextInput::SetDescriptiveText(wxString const& hint){searching=true;editor->SetHint(hint);SendSizeEvent();Refresh();}
void TextInput::Clear(){editor->Clear();}
void TextInput::SetFocus(){editor->SetFocus();}
Card::Card(wxWindow* parent,bool content_layer):wxPanel(parent,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxBORDER_NONE|wxFULL_REPAINT_ON_RESIZE),layer(content_layer){
    SetBackgroundStyle(wxBG_STYLE_PAINT);SetBackgroundColour(content_layer?Colours().layer:Colours().card);
    Bind(wxEVT_PAINT,[this,content_layer](wxPaintEvent&){wxAutoBufferedPaintDC raw(this);wxGCDC dc(raw);auto p=Colours();dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));dc.Clear();dc.SetPen(wxPen(p.stroke));dc.SetBrush(wxBrush(content_layer?p.layer:p.card));dc.DrawRoundedRectangle(GetClientRect().Deflate(1),FromDIP(std::clamp(Preference("Workbench/Appearance/Radius",8),4,12)));});
}
Progress::Progress(wxWindow* parent,wxWindowID id,int,wxPoint const& pos,wxSize const& size):wxControl(parent,id,pos,size,wxBORDER_NONE|wxFULL_REPAINT_ON_RESIZE){
    SetBackgroundStyle(wxBG_STYLE_PAINT);SetMinSize(FromDIP(wxSize(-1,4)));
    Bind(wxEVT_PAINT,[this](wxPaintEvent&){wxAutoBufferedPaintDC raw(this);wxGCDC dc(raw);auto p=Colours();dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));dc.Clear();auto rect=GetClientRect();dc.SetPen(*wxTRANSPARENT_PEN);dc.SetBrush(wxBrush(p.stroke));dc.DrawRoundedRectangle(rect,FromDIP(2));rect.width=rect.width*std::clamp(value,0,100)/100;dc.SetBrush(wxBrush(p.accent));dc.DrawRoundedRectangle(rect,FromDIP(2));});
}
class List::Body final : public wxVListBox {
    List& owner;
public:
    Body(List& list,bool multi):wxVListBox(&list,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxBORDER_NONE|wxFULL_REPAINT_ON_RESIZE|(multi?wxLB_MULTIPLE:0)),owner(list){
        SetBackgroundColour(Colours().card);
        Bind(wxEVT_LEFT_DOWN,[this](wxMouseEvent& e){int row=VirtualHitTest(e.GetY());if(row!=wxNOT_FOUND&&owner.open_on_name&&e.GetX()<owner.ColumnWidths().front()){if(size_t(row)<owner.decorations.size()&&owner.decorations[row].series&&e.GetX()<FromDIP(32)&&owner.toggle)owner.toggle(row);else owner.Notify(wxEVT_LIST_ITEM_ACTIVATED,row);}else e.Skip();});
        Bind(wxEVT_LISTBOX,[this](wxCommandEvent& e){owner.Notify(wxEVT_LIST_ITEM_SELECTED,e.GetSelection());wxCommandEvent copy(wxEVT_LISTBOX,owner.GetId());copy.SetEventObject(&owner);copy.SetInt(e.GetSelection());owner.ProcessWindowEvent(copy);});
        Bind(wxEVT_LISTBOX_DCLICK,[this](wxCommandEvent& e){owner.Notify(wxEVT_LIST_ITEM_ACTIVATED,e.GetSelection());wxCommandEvent copy(wxEVT_LISTBOX_DCLICK,owner.GetId());copy.SetEventObject(&owner);copy.SetInt(e.GetSelection());owner.ProcessWindowEvent(copy);});
        Bind(wxEVT_CHAR,[this](wxKeyEvent& e){if(e.GetKeyCode()==WXK_RETURN)owner.Notify(wxEVT_LIST_ITEM_ACTIVATED,static_cast<int>(owner.GetFirstSelected()));else {wxListEvent key(wxEVT_LIST_KEY_DOWN,owner.GetId());key.SetEventObject(&owner);key.m_code=e.GetKeyCode();key.SetIndex(owner.GetFirstSelected());if(!owner.ProcessWindowEvent(key))e.Skip();}});
        Bind(wxEVT_RIGHT_DOWN,[this](wxMouseEvent& e){int i=VirtualHitTest(e.GetY());if(i!=wxNOT_FOUND){SetSelection(i);owner.Notify(wxEVT_LIST_ITEM_SELECTED,i);}wxContextMenuEvent menu(wxEVT_CONTEXT_MENU,owner.GetId(),ClientToScreen(e.GetPosition()));menu.SetEventObject(&owner);owner.ProcessWindowEvent(menu);});
    }
    wxCoord OnMeasureItem(size_t) const override{return FromDIP(owner.row_height==58&&Preference("Workbench/Appearance/Density",0)==1?46:owner.row_height);}
    void OnDrawItem(wxDC& dc,wxRect const& rect,size_t index) const override{owner.DrawRow(dc,rect,index);}
    void OnDrawBackground(wxDC& dc,wxRect const& rect,size_t index) const override{auto p=Colours();dc.SetPen(*wxTRANSPARENT_PEN);dc.SetBrush(wxBrush(IsSelected(index)?p.soft:p.card));dc.DrawRectangle(rect);}
};
List::List(wxWindow* parent,wxWindowID id,wxPoint const& pos,wxSize const& size,long style):wxPanel(parent,id,pos,size,wxBORDER_NONE|wxTAB_TRAVERSAL){
#if wxUSE_ACCESSIBILITY
    SetAccessible(new ListAccessibility(*this));
#endif
    SetBackgroundColour(Colours().card);auto layout=new wxBoxSizer(wxVERTICAL);header=new wxWindow(this,wxID_ANY,wxDefaultPosition,FromDIP(wxSize(-1,36)),wxFULL_REPAINT_ON_RESIZE);header->SetBackgroundStyle(wxBG_STYLE_PAINT);header->Bind(wxEVT_PAINT,&List::Header,this);
    header->Bind(wxEVT_LEFT_UP,[this](wxMouseEvent& e){int x=0;auto sizes=ColumnWidths();for(size_t i=0;i<sizes.size();++i){x+=sizes[i];if(e.GetX()<x){Notify(wxEVT_LIST_COL_CLICK,-1,static_cast<int>(i));break;}}});
    layout->Add(header,0,wxEXPAND);body=new Body(*this,!(style&wxLC_SINGLE_SEL));layout->Add(body,1,wxEXPAND);SetSizer(layout);header->Hide();
}
List::~List(){auto list_body=body;body=nullptr;header=nullptr;text={};count=0;list_body->SetItemCount(0);DestroyChildren();}
void List::SetDropTarget(wxDropTarget* target){body->SetDropTarget(target);}
wxDropTarget* List::GetDropTarget() const{return body->GetDropTarget();}
std::vector<int> List::ColumnWidths() const {auto result=widths;int available=std::max(0,body->GetClientSize().x);if(result.empty())return {available};int rest=0;for(size_t i=1;i<result.size();++i)rest+=result[i];result[0]=std::max(FromDIP(120),available-rest);if(rest+result[0]>available){double scale=double(std::max(1,available))/std::max(1,rest+result[0]);for(auto& width:result)width=static_cast<int>(width*scale);}return result;}
void List::Header(wxPaintEvent&){wxAutoBufferedPaintDC raw(header);wxGCDC dc(raw);auto p=Colours();dc.SetBackground(wxBrush(p.alternate));dc.Clear();auto sizes=ColumnWidths();int x=0;for(size_t i=0;i<columns.size();++i){Text(dc,columns[i]+(int(i)==sorted_column?(ascending?" ↑":" ↓"):""),{x+FromDIP(14),0,std::max(0,sizes[i]-FromDIP(24)),header->GetClientSize().y},p.dim,GetFont());x+=sizes[i];}}
void List::DrawRow(wxDC& dc,wxRect const& rect,size_t index) const {
    auto p=Colours();auto sizes=ColumnWidths();auto row=static_cast<long>(index);Decoration d;if(index<decorations.size())d=decorations[index];int x=rect.x;
    auto font=GetFont();auto small_font=font;small_font.SetPointSize(std::max(8,font.GetPointSize()-1));
    for(size_t col=0;col<sizes.size();++col){auto cell=wxRect(x+FromDIP(14),rect.y,sizes[col]-FromDIP(24),rect.height);auto label=GetItemText(row,static_cast<int>(col));
        if(col==0){cell.x+=FromDIP(d.indent*24);cell.width-=FromDIP(d.indent*24);if(d.series){font.SetWeight(wxFONTWEIGHT_SEMIBOLD);Text(dc,d.expanded?"⌄":"›",{cell.x,cell.y,FromDIP(18),cell.height},p.dim,font);cell.x+=FromDIP(22);cell.width-=FromDIP(22);}if(!d.detail.empty()){auto title=cell;title.height=rect.height/2+FromDIP(4);Text(dc,label,title,p.text,font);auto detail=cell;detail.y+=rect.height/2;detail.height=rect.height/2-FromDIP(2);Text(dc,d.detail,detail,p.dim,small_font);}else Text(dc,label,cell,p.text,font);}
        else if(!d.state.empty()&&col==1){auto color=StatusColour(d.state,p);dc.SetFont(small_font);int w=std::min(cell.width,dc.GetTextExtent(label).x+FromDIP(18));auto badge=wxRect(cell.x,cell.y+(cell.height-FromDIP(24))/2,w,FromDIP(24));dc.SetPen(*wxTRANSPARENT_PEN);dc.SetBrush(wxBrush(theme::Mix(p.card,color,theme::IsDark()?0.16:0.10)));dc.DrawRoundedRectangle(badge,FromDIP(5));badge.x+=FromDIP(9);badge.width-=FromDIP(12);Text(dc,label,badge,color,small_font);}
        else Text(dc,label,cell,p.dim,small_font);x+=sizes[col];}
    dc.SetPen(wxPen(p.stroke));dc.DrawLine(rect.x,rect.GetBottom(),rect.GetRight(),rect.GetBottom());
}
void List::Notify(wxEventType type,int index,int column){wxListEvent e(type,GetId());e.SetEventObject(this);e.SetIndex(index);e.SetColumn(column);ProcessWindowEvent(e);}
int List::AppendColumn(wxString const& label,int,int width){columns.push_back(label);widths.push_back(width>0?width:FromDIP(160));header->Show();Layout();return static_cast<int>(columns.size()-1);}
void List::SetColumnWidth(int column,int width){if(column>=0&&size_t(column)<widths.size())widths[column]=width;Refresh();}
long List::InsertItem(long index,wxString const& label){index=std::clamp(index,0L,count);rows.insert(rows.begin()+index,{label});SetItemCount(count+1);return index;}
void List::SetItem(long row,int column,wxString const& value){if(row<0||row>=count||column<0)return;if(size_t(row)>=rows.size())rows.resize(row+1);if(size_t(column)>=rows[row].size())rows[row].resize(column+1);rows[row][column]=value;Refresh();}
wxString List::GetItemText(long row,int column) const {if(row<0||row>=count)return {};if(text)return text(row,column);return size_t(row)<rows.size()&&column>=0&&size_t(column)<rows[row].size()?rows[row][column]:wxString();}
void List::SetItemCount(long value){count=std::max(0L,value);body->SetItemCount(count);Refresh();}
void List::DeleteAllItems(){rows.clear();decorations.clear();SetItemCount(0);}
void List::Select(long row,bool value){if(row>=0&&row<count){if(body->HasMultipleSelection())body->Select(row,value);else body->SetSelection(value?row:wxNOT_FOUND);Refresh();}}
void List::Focus(long row){if(row>=0&&row<count)body->ScrollToRow(row);}
long List::GetFirstSelected() const{return GetNextSelected(-1);}
long List::GetNextSelected(long row) const{for(long i=row+1;i<count;++i)if(body->IsSelected(i))return i;return -1;}
void List::ShowSortIndicator(int column,bool value){sorted_column=column;ascending=value;header->Refresh();}
void List::Reflow(){body->RefreshAll();}
int List::Append(wxString const& label){return static_cast<int>(InsertItem(count,label));}
bool List::Enable(bool value){body->Enable(value);return wxPanel::Enable(value);}
void List::SetFocus(){body->SetFocus();}
void List::Refresh(bool erase,wxRect const* rect){wxPanel::Refresh(erase,rect);if(body)body->Refresh(erase);if(header)header->Refresh(erase);}
Book::Book(wxWindow* parent,wxWindowID id):wxPanel(parent,id){SetBackgroundColour(Colours().layer);auto layout=new wxBoxSizer(wxVERTICAL);strip=new wxBoxSizer(wxHORIZONTAL);layout->Add(strip,0,wxEXPAND|wxBOTTOM,FromDIP(18));book=new wxSimplebook(this,wxID_ANY);layout->Add(book,1,wxEXPAND);SetSizer(layout);}
bool Book::AddPage(wxWindow* page,wxString const& title){return InsertPage(pages.size(),page,title);}
bool Book::InsertPage(size_t index,wxWindow* page,wxString const& title){auto previous=book->GetCurrentPage();page->Reparent(book);pages.insert(pages.begin()+index,page);book->InsertPage(index,page,title);auto tab=new Button(this,wxID_ANY,title);tab->SetTone(Tone::Tab);tab->Bind(wxEVT_BUTTON,[this,page](wxCommandEvent&){SetSelection(FindPage(page));});tabs.insert(tabs.begin()+index,tab);strip->Insert(index,tab,0,wxRIGHT,FromDIP(8));ChangeSelection(previous?FindPage(previous):0);Layout();return true;}
int Book::FindPage(wxWindow* page) const {auto it=std::find(pages.begin(),pages.end(),page);return it==pages.end()?wxNOT_FOUND:static_cast<int>(it-pages.begin());}
wxWindow* Book::GetCurrentPage() const{return book->GetCurrentPage();}
int Book::GetSelection() const{return book->GetSelection();}
int Book::ChangeSelection(size_t index){int old=book->ChangeSelection(index);for(size_t i=0;i<tabs.size();++i){tabs[i]->SetActive(i==index);pages[i]->Show(i==index);}book->Layout();return old;}
int Book::SetSelection(size_t index){int old=ChangeSelection(index);wxBookCtrlEvent e(wxEVT_NOTEBOOK_PAGE_CHANGED,GetId(),static_cast<int>(index),old);e.SetEventObject(this);ProcessWindowEvent(e);return old;}
wxString Book::GetPageText(size_t index) const{return tabs.at(index)->GetLabel();}
void Book::SetPageText(size_t index,wxString const& title){tabs.at(index)->SetLabel(title);Layout();}
TextEntryDialog::TextEntryDialog(wxWindow* parent, wxString const& message, wxString const& title, wxString const& value)
 : wxDialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER) {
    auto layout = new wxBoxSizer(wxVERTICAL);
    auto label = new wxStaticText(this, wxID_ANY, message); label->Wrap(FromDIP(440));
    layout->Add(label, 0, wxEXPAND | wxALL, FromDIP(20));
    input = new TextInput(this, wxID_ANY, value, wxDefaultPosition, FromDIP(wxSize(440,32)));
    layout->Add(input, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(20));
    layout->Add(DialogButtons(this, wxOK | wxCANCEL), 0, wxEXPAND | wxALL, FromDIP(20));
    SetSizerAndFit(layout); input->SetFocus(); CentreOnParent();
}
wxString GetTextFromUser(wxString const& message, wxString const& title, wxString const& value, wxWindow* parent) {
    TextEntryDialog dialog(parent, message, title, value);
    return dialog.ShowModal() == wxID_OK ? dialog.GetValue() : wxString();
}
SingleChoiceDialog::SingleChoiceDialog(wxWindow* parent, wxString const& message, wxString const& title, wxArrayString const& values, bool multiple)
 : wxDialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER) {
    auto layout = new wxBoxSizer(wxVERTICAL);
    auto label = new wxStaticText(this, wxID_ANY, message); label->Wrap(FromDIP(480));
    layout->Add(label, 0, wxEXPAND | wxALL, FromDIP(20));
    choices = new List(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(480,std::clamp<int>(static_cast<int>(values.size())*46,92,322))), wxLC_REPORT | (multiple?0:wxLC_SINGLE_SEL));
    choices->row_height = 46;
    for (auto const& value : values) choices->Append(value);
    if (!multiple && !values.empty()) choices->SetSelection(0);
    layout->Add(choices, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(20));
    auto buttons = DialogButtons(this, wxOK | wxCANCEL);
    buttons->GetAffirmativeButton()->Enable(!values.empty());
    layout->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(20));
    SetSizerAndFit(layout); choices->SetFocus(); CentreOnParent();
}
wxArrayInt SingleChoiceDialog::GetSelections() const {
    wxArrayInt selected;
    for (long row = choices->GetFirstSelected(); row != -1; row = choices->GetNextSelected(row)) selected.Add(static_cast<int>(row));
    return selected;
}
void SingleChoiceDialog::SetSelections(wxArrayInt const& selected) {
    for (long row = 0; row < choices->GetItemCount(); ++row) choices->Select(row, false);
    for (auto row : selected) choices->Select(row);
}
}
