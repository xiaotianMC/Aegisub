// SPDX-License-Identifier: ISC
#pragma once
#include <wx/control.h>
#include <wx/bitmap.h>
#include <wx/dialog.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <functional>
#include <set>
#include <string>
#include <vector>

class wxDC;
class wxSimplebook;
class wxBoxSizer;
class wxDialog;
class wxTextCtrl;
namespace workbench::ui {
struct Palette { wxColour mica, layer, card, alternate, text, dim, stroke, accent, accent_text, soft, green, amber, red; };
Palette Colours();
int Preference(char const* name, int fallback);
void RefreshStyle(wxWindow* window);
void Style(wxWindow* window);
void Heading(wxWindow* window, int points = 20);
enum class Tone { Normal, Primary, Subtle, Navigation, Chip, Tab };
class Button : public wxControl {
    Tone tone = Tone::Normal;
    bool hovered = false, pressed = false, active = false;
    wxString glyph;
    wxBitmap glyph_bitmap;
    wxColour glyph_colour;
    int glyph_pixels = 0;
    void DrawGlyph(wxDC&, wxRect const&, wxColour const&);
    void Paint(wxPaintEvent&);
    void Activate();
protected:
    wxSize DoGetBestSize() const override;
public:
    Button(wxWindow* parent, wxWindowID id, wxString const& label,
           wxPoint const& pos = wxDefaultPosition, wxSize const& size = wxDefaultSize,
           long style = 0, wxValidator const& validator = wxDefaultValidator, wxString const& name = wxASCII_STR("workbench-button"));
    void SetLabel(wxString const& label) override;
    void SetTone(Tone value);
    void SetActive(bool value);
    bool IsActive() const { return active; }
    void SetGlyph(wxString const& value);
    bool Enable(bool value = true) override;
};
struct Action { wxString label; std::function<void()> run; bool enabled = true; wxString name; };
void Menu(wxWindow* anchor, std::vector<Action> actions);
class Choice final : public Button {
    wxArrayString values;
    int selection = wxNOT_FOUND;
public:
    Choice(wxWindow* parent, wxWindowID id);
    int Append(wxString const& text);
    void SetSelection(int index);
    int GetSelection() const { return selection; }
    wxString GetStringSelection() const;
    int FindString(wxString const& text) const { return values.Index(text); }
    unsigned GetCount() const { return static_cast<unsigned>(values.size()); }
    void Clear() { values.clear(); SetSelection(wxNOT_FOUND); }
};
class CheckBox : public Button {
    bool checked = false, radio;
protected:
    wxSize DoGetBestSize() const override;
public:
    CheckBox(wxWindow* parent,wxWindowID id,wxString const& text,wxPoint const& pos=wxDefaultPosition,wxSize const& size=wxDefaultSize,long style=0,wxValidator const& validator=wxDefaultValidator,wxString const& name=wxASCII_STR("workbench-check"),bool radio=false);
    bool GetValue() const { return checked; }
    void SetValue(bool value);
    bool IsRadio() const { return radio; }
};
class RadioButton final : public CheckBox {
public:
    RadioButton(wxWindow* parent,wxWindowID id,wxString const& text,wxPoint const& pos=wxDefaultPosition,wxSize const& size=wxDefaultSize,long style=0,wxValidator const& validator=wxDefaultValidator,wxString const& name=wxASCII_STR("workbench-radio"))
        :CheckBox(parent,id,text,pos,size,style,validator,name,true){}
};
class DialogButtonSizer final : public wxBoxSizer {
    Button* affirmative = nullptr;
public:
    DialogButtonSizer(wxDialog* dialog,long flags);
    Button* GetAffirmativeButton() const { return affirmative; }
};
DialogButtonSizer* DialogButtons(wxDialog* dialog,long flags);
// The editable text uses the toolkit's IME engine; its border, fill and focus ring are drawn here.
class TextInput : public wxPanel {
    wxTextCtrl* editor;
    bool searching = false;
protected:
    wxSize DoGetBestSize() const override;
public:
    TextInput(wxWindow* parent,wxWindowID id,wxString const& value=wxEmptyString,wxPoint const& pos=wxDefaultPosition,wxSize const& size=wxDefaultSize,long style=0,wxValidator const& validator=wxDefaultValidator,wxString const& name=wxASCII_STR("workbench-input"));
    wxString GetValue() const;
    void SetValue(wxString const& value);
    void ChangeValue(wxString const& value);
    void SetHint(wxString const& hint);
    void SetDescriptiveText(wxString const& hint);
    void Clear();
    void SetFocus() override;
};
using SearchInput = TextInput;
class Card : public wxPanel {
    bool layer;
public:
    Card(wxWindow* parent, bool content_layer = false);
    bool IsLayer() const { return layer; }
};
class Progress final : public wxControl {
    int value = 0;
public:
    Progress(wxWindow* parent, wxWindowID id, int range, wxPoint const& pos = wxDefaultPosition, wxSize const& size = wxDefaultSize);
    void SetValue(int amount) { value = amount; Refresh(); }
};
class List : public wxPanel {
    class Body;
    Body* body = nullptr;
    wxWindow* header = nullptr;
    std::vector<wxString> columns;
    std::vector<int> widths;
    std::vector<std::vector<wxString>> rows;
    long count = 0;
    int sorted_column = -1;
    bool ascending = true;
    void Header(wxPaintEvent&);
    std::vector<int> ColumnWidths() const;
    void DrawRow(wxDC&, wxRect const&, size_t) const;
    void Notify(wxEventType type, int index, int column = -1);
public:
    struct Decoration { wxString detail; std::string state; int indent = 0; bool series = false; int done = 0, total = 0; bool expanded = false; };
    std::vector<Decoration> decorations;
    std::function<wxString(long, long)> text;
    int row_height = 58;
    bool open_on_name = false;
    std::function<void(long)> toggle;
    explicit List(wxWindow* parent, wxWindowID id = wxID_ANY, wxPoint const& pos = wxDefaultPosition,
                  wxSize const& size = wxDefaultSize, long style = wxLC_REPORT | wxLC_SINGLE_SEL);
    ~List() override;
    void SetDropTarget(wxDropTarget* target) override;
    wxDropTarget* GetDropTarget() const;
    int AppendColumn(wxString const& label, int format = wxLIST_FORMAT_LEFT, int width = -1);
    void SetColumnWidth(int column, int width);
    long InsertItem(long index, wxString const& label);
    void SetItem(long row, int column, wxString const& value);
    wxString GetItemText(long row, int column = 0) const;
    long GetItemCount() const { return count; }
    void SetItemCount(long value);
    void DeleteAllItems();
    void Select(long row, bool value = true);
    void Focus(long row);
    long GetFirstSelected() const;
    long GetNextSelected(long row) const;
    long GetSelectedItemCount() const { long selected=0; for(long i=GetFirstSelected();i!=-1;i=GetNextSelected(i))++selected; return selected; }
    void ShowSortIndicator(int column, bool ascending = true);
    void Reflow();
    int Append(wxString const& label);
    void Clear() { DeleteAllItems(); }
    int GetSelection() const { return static_cast<int>(GetFirstSelected()); }
    void SetSelection(int row) { Select(row); }
    wxString GetStringSelection() const { return GetItemText(GetFirstSelected()); }
    wxString GetString(unsigned index) const { return GetItemText(index); }
    unsigned GetCount() const { return static_cast<unsigned>(count); }
    bool Enable(bool value = true) override;
    void SetFocus() override;
    void Refresh(bool erase = true, wxRect const* rect = nullptr) override;
};
class Book final : public wxPanel {
    wxSimplebook* book;
    wxBoxSizer* strip;
    std::vector<Button*> tabs;
    std::vector<wxWindow*> pages;
public:
    Book(wxWindow* parent, wxWindowID id = wxID_ANY);
    bool AddPage(wxWindow* page, wxString const& title);
    bool InsertPage(size_t index, wxWindow* page, wxString const& title);
    int FindPage(wxWindow* page) const;
    wxWindow* GetCurrentPage() const;
    int GetSelection() const;
    int ChangeSelection(size_t index);
    int SetSelection(size_t index);
    wxString GetPageText(size_t index) const;
    void SetPageText(size_t index, wxString const& title);
};
class TextEntryDialog final : public wxDialog {
    TextInput* input;
public:
    TextEntryDialog(wxWindow* parent, wxString const& message, wxString const& title, wxString const& value = {});
    wxString GetValue() const { return input->GetValue(); }
    void SetValue(wxString const& value) { input->SetValue(value); }
};
wxString GetTextFromUser(wxString const& message, wxString const& title, wxString const& value, wxWindow* parent);
class SingleChoiceDialog : public wxDialog {
    List* choices;
public:
    SingleChoiceDialog(wxWindow* parent, wxString const& message, wxString const& title, wxArrayString const& values, bool multiple = false);
    int GetSelection() const { return choices->GetSelection(); }
    void SetSelection(int index) { choices->SetSelection(index); }
    wxArrayInt GetSelections() const;
    void SetSelections(wxArrayInt const& selected);
};
class MultiChoiceDialog final : public SingleChoiceDialog {
public:
    MultiChoiceDialog(wxWindow* parent, wxString const& message, wxString const& title, wxArrayString const& values)
        : SingleChoiceDialog(parent, message, title, values, true) {}
};
}
