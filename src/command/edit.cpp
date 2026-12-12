// Copyright (c) 2005-2010, Niels Martin Hansen
// Copyright (c) 2005-2010, Rodrigo Braz Monteiro
// Copyright (c) 2010, Amar Takhar
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//   * Redistributions of source code must retain the above copyright notice,
//     this list of conditions and the following disclaimer.
//   * Redistributions in binary form must reproduce the above copyright notice,
//     this list of conditions and the following disclaimer in the documentation
//     and/or other materials provided with the distribution.
//   * Neither the name of the Aegisub Group nor the names of its contributors
//     may be used to endorse or promote products derived from this software
//     without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
// Aegisub Project http://www.aegisub.org/

#include "command.h"
#include "edit.h"
#include "../subtitle_project_access.h"
#include "../subtitle_row_edit.h"
#include "../subtitle_row_list_edit.h"

#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../ass_karaoke.h"
#include "../ass_override.h"
#include "../ass_style.h"
#include "../compat.h"
#include "../dialog_search_replace.h"
#include "../dialogs.h"
#include "../format.h"
#include "../frame_main.h"
#include "../include/aegisub/context.h"
#include "../initial_line_state.h"
#include "../libresrc/libresrc.h"
#include "../options.h"
#include "../project.h"
#include "../selection_controller.h"
#include "../subs_controller.h"
#include "../subs_edit_box.h"
#include "../subtitle_binding.h"
#include "../animation_group.h"
#include "../dialog_animation_editor.h"
#include "../dialog_detached_video.h"
#include "../dialog_manager.h"
#include "../subs_edit_ctrl.h"
#include "../text_selection_controller.h"
#include "../utils.h"
#include "../video_controller.h"

#include <libaegisub/address_of_adaptor.h>
#include <libaegisub/ass/karaoke.h>
#include <libaegisub/of_type_adaptor.h>
#include <libaegisub/string.h>

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/range/algorithm.hpp>
#include <boost/range/adaptor/filtered.hpp>
#include <boost/range/adaptor/indirected.hpp>
#include <boost/range/adaptor/reversed.hpp>
#include <boost/range/adaptor/sliced.hpp>
#include <boost/range/adaptor/transformed.hpp>
#include <boost/regex.hpp>
#include <boost/tokenizer.hpp>

#include <wx/clipbrd.h>
#include <wx/fontdlg.h>
#include <wx/msgdlg.h>
#include <wx/textentry.h>

namespace {
	using namespace boost::adaptors;
	using cmd::Command;

struct edit_complete final : public Command {
	CMD_NAME("edit/complete")
	STR_MENU("Complete ASS Tag")
	STR_DISP("Complete ASS Tag")
	STR_HELP("Show ASS tag and parameter completions at the cursor")
	void operator()(agi::Context *) override {
		if (auto editor = dynamic_cast<SubsTextEditCtrl*>(wxWindow::FindFocus()))
			editor->ShowCompletion();
	}
};

/// The two halves of the switch beside the edit box's times, which had
/// the mnemonics Alt+I and Alt+R as radio buttons (docs/keyboard-regions.md)
struct edit_time_unit_time final : public Command {
	CMD_NAME("edit/time_unit/time")
	STR_MENU("Show times")
	STR_DISP("Show times")
	STR_HELP("Show and type the times of lines in the edit box and the grid as h:mm:ss.cs")
	CMD_TYPE(COMMAND_VALIDATE | COMMAND_RADIO)

	bool Validate(const agi::Context *c) override {
		return c->frame && c->frame->GetEditBox();
	}
	bool IsActive(const agi::Context *c) override {
		return Validate(c) && !c->frame->GetEditBox()->TimesByFrame();
	}
	void operator()(agi::Context *c) override {
		if (Validate(c)) c->frame->GetEditBox()->ShowTimesByFrame(false);
	}
};

struct edit_time_unit_frame final : public Command {
	CMD_NAME("edit/time_unit/frame")
	STR_MENU("Show frame numbers")
	STR_DISP("Show frame numbers")
	STR_HELP("Show and type the times of lines in the edit box and the grid as frame numbers (needs a video or timecodes)")
	CMD_TYPE(COMMAND_VALIDATE | COMMAND_RADIO)

	bool Validate(const agi::Context *c) override {
		return c->frame && c->frame->GetEditBox() && c->frame->GetEditBox()->FramesAllowed();
	}
	bool IsActive(const agi::Context *c) override {
		return c->frame && c->frame->GetEditBox() && c->frame->GetEditBox()->TimesByFrame();
	}
	void operator()(agi::Context *c) override {
		if (Validate(c)) c->frame->GetEditBox()->ShowTimesByFrame(true);
	}
};

struct validate_sel_nonempty : public Command {
	CMD_TYPE(COMMAND_VALIDATE)
	bool Validate(const agi::Context *c) override {
		return c->selectionController->ReadSelectedSet().size() > 0;
	}
};

struct validate_video_and_sel_nonempty : public Command {
	CMD_TYPE(COMMAND_VALIDATE)
	bool Validate(const agi::Context *c) override {
		return c->project->VideoProvider() && !c->selectionController->ReadSelectedSet().empty();
	}
};

struct validate_sel_multiple : public Command {
	CMD_TYPE(COMMAND_VALIDATE)
	bool Validate(const agi::Context *c) override {
		return c->selectionController->ReadSelectedSet().size() > 1;
	}
};

template<typename String>
std::unique_ptr<AssDialogue> get_dialogue(String data) {
	boost::trim(data);
	try {
		// Try to interpret the line as an ASS line
		return std::make_unique<AssDialogue>(data);
	}
	catch (...) {
		// Line didn't parse correctly, assume it's plain text that
		// should be pasted in the Text field only
		auto d = std::make_unique<AssDialogue>();
		d->End = 0;
		d->Text = data;
		return d;
	}
}

template<typename Paster>
void paste_lines(agi::Context *c, SubtitleRowListEdit& staged, bool paste_over, std::string const& data, Paster&& paste_line) {
	if (data.empty()) return;

	AssDialogue *first = nullptr;
	Selection newsel;

	boost::char_separator<char> sep("\r\n");
	auto const& extradata = c->subtitleAccess->Read().Extradata;
	for (auto curdata : boost::tokenizer<boost::char_separator<char>>(data, sep)) {
		auto line = get_dialogue(curdata);
		// C1-C1c-14 (audit C3): copied lines carry "{=id}" references of the
		// document they came from. Keep the ones that resolve here (copy and
		// paste within a document) and drop the rest instead of storing
		// dangling references.
		auto ids = line->ExtradataIds.get();
		auto kept = std::remove_if(ids.begin(), ids.end(), [&](uint32_t id) {
			return std::none_of(extradata.begin(), extradata.end(), [&](ExtradataEntry const& e) { return e.id == id; });
		});
		if (kept != ids.end()) {
			ids.erase(kept, ids.end());
			line->ExtradataIds = ids;
		}
		animation_group::StripForPlainCopy(c->subtitleAccess->Read(), *line);
		AssDialogue *inserted = paste_line(std::move(line));
		if (!inserted)
			break;

		newsel.insert(inserted);
		if (!first)
			first = inserted;
	}

	if (first) {
		staged.Commit(_("paste"), paste_over ? AssFile::COMMIT_DIAG_FULL : AssFile::COMMIT_DIAG_ADDREM);

		if (!paste_over)
			staged.Select(std::move(newsel), first);
	}
}

bool paste_over(std::vector<bool> const& pasteOverOptions, AssDialogue &new_line, AssDialogue &old_line) {
	if (pasteOverOptions.size() < 11) return false;

	if (pasteOverOptions[0])  old_line.Comment   = new_line.Comment;
	if (pasteOverOptions[1])  old_line.Layer     = new_line.Layer;
	if (pasteOverOptions[2])  old_line.Start     = new_line.Start;
	if (pasteOverOptions[3])  old_line.End       = new_line.End;
	if (pasteOverOptions[4])  old_line.Style     = new_line.Style;
	if (pasteOverOptions[5])  old_line.Actor     = new_line.Actor;
	if (pasteOverOptions[6])  old_line.Margin[0] = new_line.Margin[0];
	if (pasteOverOptions[7])  old_line.Margin[1] = new_line.Margin[1];
	if (pasteOverOptions[8])  old_line.Margin[2] = new_line.Margin[2];
	if (pasteOverOptions[9])  old_line.Effect    = new_line.Effect;
	if (pasteOverOptions[10]) old_line.Text      = new_line.Text;

	return true;
}

struct parsed_line {
	AssDialogue *line;
	std::vector<std::unique_ptr<AssDialogueBlock>> blocks;

	parsed_line(AssDialogue *line) : line(line), blocks(line->ParseTags()) { }
	parsed_line(parsed_line&& r) = default;

	const AssOverrideTag *find_tag(int blockn, std::string const& tag_name, std::string const& alt) const {
		for (auto ovr : blocks | sliced(0, blockn + 1) | reversed | agi::of_type<AssDialogueBlockOverride>()) {
			for (auto const& tag : ovr->Tags | reversed) {
				if (tag.Name == tag_name || tag.Name == alt)
					return &tag;
			}
		}
		return nullptr;
	}

	template<typename T>
	T get_value(int blockn, T initial, std::string const& tag_name, std::string const& alt = "") const {
		auto tag = find_tag(blockn, tag_name, alt);
		if (tag)
			return tag->Params[0].template Get<T>(initial);
		return initial;
	}

	int block_at_pos(int pos) const {
		auto const& text = line->Text.get();
		int n = 0;
		int max = text.size() - 1;
		bool in_block = false;

		for (int i = 0; i <= max; ++i) {
			if (text[i] == '{') {
				if (!in_block && i > 0 && pos >= 0)
					++n;
				in_block = true;
			}
			else if (text[i] == '}' && in_block) {
				in_block = false;
				if (pos > 0 && (i + 1 == max || text[i + 1] != '{'))
					n++;
			}
			else if (!in_block) {
				if (--pos == 0)
					return n + (i < max && text[i + 1] == '{');
			}
		}

		return n - in_block;
	}

	int set_tag(std::string const& tag, std::string const& value, int norm_pos, int orig_pos) {
		int blockn = block_at_pos(norm_pos);

		AssDialogueBlockPlain *plain = nullptr;
		AssDialogueBlockOverride *ovr = nullptr;
		while (blockn >= 0 && !plain && !ovr) {
			AssDialogueBlock *block = blocks[blockn].get();
			switch (block->GetType()) {
			case AssBlockType::PLAIN:
				plain = static_cast<AssDialogueBlockPlain *>(block);
				break;
			case AssBlockType::DRAWING:
				--blockn;
				break;
			case AssBlockType::COMMENT:
				--blockn;
				orig_pos = line->Text.get().rfind('{', orig_pos);
				break;
			case AssBlockType::OVERRIDE:
				ovr = static_cast<AssDialogueBlockOverride*>(block);
				break;
			}
		}

		// If we didn't hit a suitable block for inserting the override just put
		// it at the beginning of the line
		if (blockn < 0)
			orig_pos = 0;

		std::string insert(tag + value);
		int shift = insert.size();
		if (plain || blockn < 0) {
			std::string_view text = line->Text.get();
			line->Text = agi::Str(text.substr(0, orig_pos), "{", insert, "}", text.substr(orig_pos));
			shift += 2;
			blocks = line->ParseTags();
		}
		else if (ovr) {
			std::string alt;
			if (tag == "\\c") alt = "\\1c";
			// Remove old of same
			bool found = false;
			for (size_t i = 0; i < ovr->Tags.size(); i++) {
				std::string const& name = ovr->Tags[i].Name;
				if (tag == name || alt == name) {
					shift -= ((std::string)ovr->Tags[i]).size();
					if (found) {
						ovr->Tags.erase(ovr->Tags.begin() + i);
						i--;
					}
					else {
						ovr->Tags[i].Params[0].Set(value);
						found = true;
					}
				}
			}
			if (!found)
				ovr->AddTag(insert);

			line->UpdateText(blocks);
		}
		else
			assert(false);

		return shift;
	}
};

int normalize_pos(std::string const& text, int pos) {
	int plain_len = 0;
	bool in_block = false;

	for (int i = 0, max = text.size() - 1; i < pos && i <= max; ++i) {
		if (text[i] == '{')
			in_block = true;
		if (!in_block)
			++plain_len;
		if (text[i] == '}' && in_block)
			in_block = false;
	}

	return plain_len;
}

template<typename Func>
void update_lines(const agi::Context *c, wxString const& undo_msg, Func&& f) {
	auto scope = c->subtitleAccess->TryWrite(); if (!scope) return;
    SubtitleRowEdit staged(c);
	const auto active_line = c->selectionController->ReadActiveLine();
	if (!active_line) return;
	const int sel_start = c->textSelectionController->GetSelectionStart();
	const int sel_end = c->textSelectionController->GetSelectionEnd();
	const int norm_sel_start = normalize_pos(active_line->Text, sel_start);
	const int norm_sel_end = normalize_pos(active_line->Text, sel_end);
	int active_sel_shift = 0;

	for (const auto line : staged.rows) {
		int shift = f(line, sel_start, sel_end, norm_sel_start, norm_sel_end);
		if (line->Id == active_line->Id)
			active_sel_shift = shift;
	}

	auto const& sel = c->selectionController->ReadSelectedSet();
	auto edit = c->subtitleAccess->Edit(scope->Lease());
    edit.UpdateRows(staged.Values());
    edit.Commit(undo_msg, AssFile::COMMIT_DIAG_TEXT, -1, sel.size() == 1 ? (*sel.begin())->Id : 0);
	if (active_sel_shift != 0)
		c->textSelectionController->SetSelection(sel_start + active_sel_shift, sel_end + active_sel_shift);
}

void toggle_override_tag(const agi::Context *c, bool (AssStyle::*field), const char *tag, wxString const& undo_msg) {
	update_lines(c, undo_msg, [&](AssDialogue *line, int sel_start, int sel_end, int norm_sel_start, int norm_sel_end) {
		AssStyle const* const style = c->subtitleAccess->Read().GetStyle(line->Style);
		bool state = style ? style->*field : AssStyle().*field;

		parsed_line parsed(line);
		int blockn = parsed.block_at_pos(norm_sel_start);

		state = parsed.get_value(blockn, state, tag);

		int shift = parsed.set_tag(tag, state ? "0" : "1", norm_sel_start, sel_start);
		if (sel_start != sel_end)
			parsed.set_tag(tag, state ? "1" : "0", norm_sel_end, sel_end + shift);
		return shift;
	});
}

void show_color_picker(const agi::Context *c, agi::Color (AssStyle::*field), const char *tag, const char *alt, const char *alpha) {
	// C1-C1c-13 (audit B6): the live preview runs inside the colour dialog's
	// modal loop, so it is an Interaction over the selected rows rather than a
	// plain write scope: every preview checks that nothing else has changed the
	// model since the previous one, and Cancel only undoes the preview when it
	// is still the latest change. Any other commit during the dialog ends the
	// preview; that commit is never undone.
	SubtitleRowEdit staged(c);
	const auto active_line = c->selectionController->ReadActiveLine();
	if (staged.rows.empty() || !active_line) return;
	const int active_id = active_line->Id;
	std::vector<int> targets;
	for (auto line : staged.rows) targets.push_back(line->Id);
	auto session = c->subtitleAccess->TryBeginInteraction(targets);
	if (!session) return;
	agi::Color initial_color;
	const int sel_start = c->textSelectionController->GetSelectionStart();
	const int sel_end = c->textSelectionController->GetSelectionStart();
	const int norm_sel_start = normalize_pos(active_line->Text, sel_start);

	auto const& sel = c->selectionController->ReadSelectedSet();
	const int single_line_id = sel.size() == 1 ? (*sel.begin())->Id : 0;
	using line_info = std::pair<agi::Color, parsed_line>;
	std::vector<line_info> lines;
	for (auto line : staged.rows) {
		AssStyle const* const style = c->subtitleAccess->Read().GetStyle(line->Style);
		agi::Color color = (style ? style->*field : AssStyle().*field);

		parsed_line parsed(line);
		int blockn = parsed.block_at_pos(norm_sel_start);

		int a = parsed.get_value(blockn, (int)color.a, alpha, "\\alpha");
		color = parsed.get_value(blockn, color, tag, alt);
		color.a = a;

		if (line->Id == active_id)
			initial_color = color;

		lines.emplace_back(color, std::move(parsed));
	}

	int active_shift = 0;
	int commit_id = -1;
	bool previewed = false;
	bool ok = GetColorFromUser(c->parent, initial_color, true, [&](agi::Color new_color) {
		if (!session || !session->Current()) return;
		for (auto& line : lines) {
			int shift = line.second.set_tag(tag, new_color.GetAssOverrideFormatted(), norm_sel_start, sel_start);
			if (new_color.a != line.first.a) {
				shift += line.second.set_tag(alpha, agi::format("&H%02X&", (int)new_color.a), norm_sel_start, sel_start + shift);
				line.first.a = new_color.a;
			}

			if (line.second.line->Id == active_id)
				active_shift = shift;
		}

		session->UpdateRows(staged.Values());
		commit_id = session->Commit(_("set color"), AssFile::COMMIT_DIAG_TEXT, commit_id, single_line_id);
		previewed = true;
		if (active_shift)
			c->textSelectionController->SetSelection(sel_start + active_shift, sel_start + active_shift);
	});

	// Current(): no revision since this session's own last preview commit, so
	// the top of the undo stack is that preview.
	const bool undo_preview = !ok && previewed && session->Current();
	session->End();
	if (undo_preview) {
		c->subsController->Undo();
		c->textSelectionController->SetSelection(sel_start, sel_end);
	}
}

struct edit_color_primary final : public Command {
	CMD_NAME("edit/color/primary")
	CMD_ICON(button_color_one)
	STR_MENU("Primary Color...")
	STR_DISP("Primary Color")
	STR_HELP("Set the primary fill color (\\c) at the cursor position")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		show_color_picker(c, &AssStyle::primary, "\\c", "\\1c", "\\1a");
	}
};

struct edit_color_secondary final : public Command {
	CMD_NAME("edit/color/secondary")
	CMD_ICON(button_color_two)
	STR_MENU("Secondary Color...")
	STR_DISP("Secondary Color")
	STR_HELP("Set the secondary (karaoke) fill color (\\2c) at the cursor position")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		show_color_picker(c, &AssStyle::secondary, "\\2c", "", "\\2a");
	}
};

struct edit_color_outline final : public Command {
	CMD_NAME("edit/color/outline")
	CMD_ICON(button_color_three)
	STR_MENU("Outline Color...")
	STR_DISP("Outline Color")
	STR_HELP("Set the outline color (\\3c) at the cursor position")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		show_color_picker(c, &AssStyle::outline, "\\3c", "", "\\3a");
	}
};

struct edit_color_shadow final : public Command {
	CMD_NAME("edit/color/shadow")
	CMD_ICON(button_color_four)
	STR_MENU("Shadow Color...")
	STR_DISP("Shadow Color")
	STR_HELP("Set the shadow color (\\4c) at the cursor position")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		show_color_picker(c, &AssStyle::shadow, "\\4c", "", "\\4a");
	}
};

struct edit_style_bold final : public Command {
	CMD_NAME("edit/style/bold")
	CMD_ICON(button_bold)
	STR_MENU("Toggle Bold")
	STR_DISP("Toggle Bold")
	STR_HELP("Toggle bold (\\b) for the current selection or at the current cursor position")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		toggle_override_tag(c, &AssStyle::bold, "\\b", _("toggle bold"));
	}
};

struct edit_style_italic final : public Command {
	CMD_NAME("edit/style/italic")
	CMD_ICON(button_italics)
	STR_MENU("Toggle Italics")
	STR_DISP("Toggle Italics")
	STR_HELP("Toggle italics (\\i) for the current selection or at the current cursor position")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		toggle_override_tag(c, &AssStyle::italic, "\\i", _("toggle italic"));
	}
};

struct edit_style_underline final : public Command {
	CMD_NAME("edit/style/underline")
	CMD_ICON(button_underline)
	STR_MENU("Toggle Underline")
	STR_DISP("Toggle Underline")
	STR_HELP("Toggle underline (\\u) for the current selection or at the current cursor position")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		toggle_override_tag(c, &AssStyle::underline, "\\u", _("toggle underline"));
	}
};

struct edit_style_strikeout final : public Command {
	CMD_NAME("edit/style/strikeout")
	CMD_ICON(button_strikeout)
	STR_MENU("Toggle Strikeout")
	STR_DISP("Toggle Strikeout")
	STR_HELP("Toggle strikeout (\\s) for the current selection or at the current cursor position")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		toggle_override_tag(c, &AssStyle::strikeout, "\\s", _("toggle strikeout"));
	}
};

struct edit_font final : public Command {
	CMD_NAME("edit/font")
	CMD_ICON(button_fontname)
	STR_MENU("Font Face...")
	STR_DISP("Font Face")
	STR_HELP("Select a font face and size")

	void operator()(agi::Context *c) override {
		// C1-C1c-13 (audit B6): refuse before the dialog, but do not hold the
		// write lease across the font dialog. update_lines() below stages the
		// rows from the live model with its own scope after the choice.
		if (!c->subtitleAccess->TryWrite()) return;
		auto const* current = c->selectionController->ReadActiveLine();
		if (!current) return;
		AssDialogue active_copy(static_cast<AssDialogueBase const&>(*current));
        const parsed_line active(&active_copy);
		const int insertion_point = normalize_pos(active.line->Text, c->textSelectionController->GetInsertionPoint());

		auto font_for_line = [&](parsed_line const& line) -> wxFont {
			const int blockn = line.block_at_pos(insertion_point);

			const AssStyle *style = c->subtitleAccess->Read().GetStyle(line.line->Style);
			const AssStyle default_style;
			if (!style)
				style = &default_style;

			return wxFont(
				line.get_value(blockn, (int)style->fontsize, "\\fs"),
				wxFONTFAMILY_DEFAULT,
				line.get_value(blockn, style->italic, "\\i") ? wxFONTSTYLE_ITALIC : wxFONTSTYLE_NORMAL,
				line.get_value(blockn, style->bold, "\\b") ? wxFONTWEIGHT_BOLD : wxFONTWEIGHT_NORMAL,
				line.get_value(blockn, style->underline, "\\u"),
				to_wx(line.get_value(blockn, style->font, "\\fn")));
		};

		const wxFont initial = font_for_line(active);
		const wxFont font = wxGetFontFromUser(c->parent, initial);
		if (!font.Ok() || font == initial) return;

		update_lines(c, _("set font"), [&](AssDialogue *line, int sel_start, int, int norm_sel_start, int) {
			parsed_line parsed(line);
			const wxFont startfont = font_for_line(parsed);
			int shift = 0;
			auto do_set_tag = [&](const char *tag_name, std::string const& value) {
				shift += parsed.set_tag(tag_name, value, norm_sel_start, sel_start + shift);
			};

			if (font.GetFaceName() != startfont.GetFaceName())
				do_set_tag("\\fn", from_wx(font.GetFaceName()));
			if (font.GetPointSize() != startfont.GetPointSize())
				do_set_tag("\\fs", std::to_string(font.GetPointSize()));
			if (font.GetWeight() != startfont.GetWeight())
				do_set_tag("\\b", std::to_string(font.GetWeight() == wxFONTWEIGHT_BOLD));
			if (font.GetStyle() != startfont.GetStyle())
				do_set_tag("\\i", std::to_string(font.GetStyle() == wxFONTSTYLE_ITALIC));
			if (font.GetUnderlined() != startfont.GetUnderlined())
				do_set_tag("\\u", std::to_string(font.GetUnderlined()));

			return shift;
		});
	}
};

struct edit_find_replace final : public Command {
	CMD_NAME("edit/find_replace")
	CMD_ICON(find_replace_menu)
	STR_MENU("Find and R&eplace...")
	STR_DISP("Find and Replace")
	STR_HELP("Find and replace words in subtitles")

	void operator()(agi::Context *c) override {
		c->videoController->Stop();
		ShowSearchReplaceDialog(c, true);
	}
};

static void copy_lines(agi::Context *c) {
	SetClipboard(join(c->selectionController->ReadSortedSelection()
		| transformed([&](AssDialogue const* d) {
            AssDialogue plain(static_cast<AssDialogueBase const&>(*d));
            animation_group::StripForPlainCopy(c->subtitleAccess->Read(), plain);
            return plain.GetEntryData();
        }),
		"\r\n"));
}

static void delete_lines(agi::Context *c, wxString const& commit_message) {
    SubtitleRowListEdit staged(c);
	auto const& sel = staged.selection;
    std::set<AssDialogue const*> readonly_selection(sel.begin(), sel.end());

	// Find a line near the active line not being deleted to make the new active line
	AssDialogue *pre_sel = nullptr;
	AssDialogue *post_sel = nullptr;
	bool hit_selection = false;

	for (auto& diag : staged.file.Events) {
		if (sel.count(&diag))
			hit_selection = true;
		else if (hit_selection && !post_sel) {
			post_sel = &diag;
			break;
		}
		else
			pre_sel = &diag;
	}

	// Remove the selected lines, but defer the deletion until after we select
	// different lines. We can't just change the selection first because we may
	// need to create a new dialogue line for it, and we can't select dialogue
	// lines until after they're committed.
	std::vector<std::unique_ptr<AssDialogue>> to_delete;
	staged.file.Events.remove_and_dispose_if([&readonly_selection](AssDialogue const& e) {
		return readonly_selection.count(&e);
	}, [&](AssDialogue *e) {
		to_delete.emplace_back(e);
	});

	AssDialogue *new_active = post_sel;
	if (!new_active)
		new_active = pre_sel;
	// If we didn't get a new active line then we just deleted all the dialogue
	// lines, so make a new one
	if (!new_active) {
		new_active = new AssDialogue;
		staged.file.Events.push_back(*new_active);
	}

	staged.Commit(commit_message, AssFile::COMMIT_DIAG_ADDREM);
	staged.Select({ new_active }, new_active);
}

struct edit_line_copy final : public validate_sel_nonempty {
	CMD_NAME("edit/line/copy")
	CMD_ICON(copy_button)
	STR_MENU("&Copy Lines")
	STR_DISP("Copy Lines")
	STR_HELP("Copy subtitles to the clipboard")

	void operator()(agi::Context *c) override {
		// Ideally we'd let the control's keydown handler run and only deal
		// with the events not processed by it, but that doesn't seem to be
		// possible with how wx implements key event handling - the native
		// platform processing is evoked only if the wx event is unprocessed,
		// and there's no way to do something if the native platform code leaves
		// it unprocessed

		if (wxTextEntryBase *ctrl = dynamic_cast<wxTextEntryBase*>(c->parent->FindFocus()))
			ctrl->Copy();
		else {
			copy_lines(c);
		}
	}
};

struct edit_line_cut: public validate_sel_nonempty {
	CMD_NAME("edit/line/cut")
	CMD_ICON(cut_button)
	STR_MENU("Cu&t Lines")
	STR_DISP("Cut Lines")
	STR_HELP("Cut subtitles")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		if (wxTextEntryBase *ctrl = dynamic_cast<wxTextEntryBase*>(c->parent->FindFocus()))
			ctrl->Cut();
		else {
			copy_lines(c);
			delete_lines(c, _("cut lines"));
		}
	}
};

struct edit_line_delete final : public validate_sel_nonempty {
	CMD_NAME("edit/line/delete")
	CMD_ICON(delete_button)
	STR_MENU("De&lete Lines")
	STR_DISP("Delete Lines")
	STR_HELP("Delete currently selected lines")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		delete_lines(c, _("delete lines"));
	}
};

static void duplicate_lines(agi::Context *c, int shift) {
    for(auto row:c->selectionController->ReadSelectedSet())
        if(!animation_group::GroupForRow(c->subtitleAccess->Read(),*row).empty())
            throw std::runtime_error("Animation group rows cannot be split. Copy the restored text as ordinary subtitles first.");
    SubtitleRowListEdit staged(c);
	auto const& sel = staged.selection;
    std::set<AssDialogue const*> readonly_selection(sel.begin(), sel.end());
    auto in_selection = [&](AssDialogue const& d) { return readonly_selection.count(&d); };

	Selection new_sel;
	AssDialogue *new_active = nullptr;

	auto start = staged.file.Events.begin();
	auto end = staged.file.Events.end();
	while (start != end) {
		// Find the first line in the selection
		start = std::find_if(start, end, in_selection);
		if (start == end) break;

		// And the last line in this contiguous selection
		auto insert_pos = std::find_if_not(start, end, in_selection);
		auto last = std::prev(insert_pos);

		// Duplicate each of the selected lines, inserting them in a block
		// after the selected block
		do {
			auto old_diag = &*start;
			auto new_diag = new AssDialogue(*old_diag);

			staged.file.Events.insert(insert_pos, *new_diag);
			new_sel.insert(new_diag);
			if (!new_active)
				new_active = new_diag;

			if (shift) {
				int cur_frame = c->videoController->GetFrameN();
				int old_start = c->videoController->FrameAtTime(new_diag->Start, agi::vfr::START);
				int old_end = c->videoController->FrameAtTime(new_diag->End, agi::vfr::END);

				// If the current frame isn't within the range of the line then
				// splitting doesn't make any sense, so instead just duplicate
				// the line and set the new one to just this frame
				if (cur_frame < old_start || cur_frame > old_end) {
					new_diag->Start = c->videoController->TimeAtFrame(cur_frame, agi::vfr::START);
					new_diag->End = c->videoController->TimeAtFrame(cur_frame, agi::vfr::END);
				}
				/// @todo This does dumb things when old_start == old_end
				else if (shift < 0) {
					old_diag->End = c->videoController->TimeAtFrame(cur_frame - 1, agi::vfr::END);
					new_diag->Start = c->videoController->TimeAtFrame(cur_frame, agi::vfr::START);
				}
				else {
					old_diag->End = c->videoController->TimeAtFrame(cur_frame, agi::vfr::END);
					new_diag->Start = c->videoController->TimeAtFrame(cur_frame + 1, agi::vfr::START);
				}

				/// @todo also split \t and \move?
			}
		} while (start++ != last);

		// Skip over the lines we just made
		start = insert_pos;
	}

	if (new_sel.empty()) return;

	staged.Commit(shift ? _("split") : _("duplicate lines"), AssFile::COMMIT_DIAG_ADDREM);

	staged.Select(std::move(new_sel), new_active);
}

struct edit_line_duplicate final : public validate_sel_nonempty {
	CMD_NAME("edit/line/duplicate")
	STR_MENU("&Duplicate Lines")
	STR_DISP("Duplicate Lines")
	STR_HELP("Duplicate the selected lines")

	void operator()(agi::Context *c) override {
        auto const& file=c->subtitleAccess->Read();
        for(auto row:c->selectionController->ReadSelectedSet()) if(!animation_group::GroupForRow(file,*row).empty()) {
            animation_group::ApplySelected(c,animation_group::Operation::Duplicate);
            return;
        }
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		duplicate_lines(c, 0);
	}
};

struct edit_line_duplicate_shift final : public validate_video_and_sel_nonempty {
	CMD_NAME("edit/line/split/after")
	STR_MENU("Split lines after current frame")
	STR_DISP("Split lines after current frame")
	STR_HELP("Split the current line into a line which ends on the current frame and a line which starts on the next frame")
	CMD_TYPE(COMMAND_VALIDATE)

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		duplicate_lines(c, 1);
	}
};

struct edit_line_duplicate_shift_back final : public validate_video_and_sel_nonempty {
	CMD_NAME("edit/line/split/before")
	STR_MENU("Split lines before current frame")
	STR_DISP("Split lines before current frame")
	STR_HELP("Split the current line into a line which ends on the previous frame and a line which starts on the current frame")
	CMD_TYPE(COMMAND_VALIDATE)

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		duplicate_lines(c, -1);
	}
};

static void combine_lines(agi::Context *c, void (*combiner)(AssDialogue *, AssDialogue *), wxString const& message) {
    SubtitleRowListEdit staged(c);
	auto sel = staged.SortedSelection();

	AssDialogue *first = sel[0];
	combiner(first, nullptr);
	for (size_t i = 1; i < sel.size(); ++i) {
		combiner(first, sel[i]);
		first->End = std::max(first->End, sel[i]->End);
		delete sel[i];
	}

	staged.Commit(message, AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_FULL);
	staged.Select({first}, first);
}

static void combine_karaoke(AssDialogue *first, AssDialogue *second) {
	if (second)
		first->Text = agi::Str(first->Text.get(), "{\\k", std::to_string((second->End - second->Start) / 10), "}", second->Text.get());
	else
		first->Text = agi::Str("{\\k", std::to_string((first->End - first->Start) / 10), "}", first->Text.get());
}

static void combine_concat(AssDialogue *first, AssDialogue *second) {
	if (second)
		first->Text = agi::Str(first->Text.get(), " ", second->Text.get());
}

static void combine_drop(AssDialogue *, AssDialogue *) { }

struct edit_line_join_as_karaoke final : public validate_sel_multiple {
	CMD_NAME("edit/line/join/as_karaoke")
	STR_MENU("As &Karaoke")
	STR_DISP("As Karaoke")
	STR_HELP("Join selected lines in a single one, as karaoke")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		combine_lines(c, combine_karaoke, _("join as karaoke"));
	}
};

struct edit_line_join_concatenate final : public validate_sel_multiple {
	CMD_NAME("edit/line/join/concatenate")
	STR_MENU("&Concatenate")
	STR_DISP("Concatenate")
	STR_HELP("Join selected lines in a single one, concatenating text together")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		combine_lines(c, combine_concat, _("join lines"));
	}
};

struct edit_line_join_keep_first final : public validate_sel_multiple {
	CMD_NAME("edit/line/join/keep_first")
	STR_MENU("Keep &First")
	STR_DISP("Keep First")
	STR_HELP("Join selected lines in a single one, keeping text of first and discarding remaining")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		combine_lines(c, combine_drop, _("join lines"));
	}
};

static bool try_paste_lines(agi::Context *c) {
    SubtitleRowListEdit staged(c);
	std::string data = GetClipboard();
	boost::trim_left(data);
	if (!data.starts_with("Dialogue:")) return false;

	EntryList<AssDialogue> parsed;
	boost::char_separator<char> sep("\r\n");
	for (auto curdata : boost::tokenizer<boost::char_separator<char>>(data, sep)) {
		boost::trim(curdata);
		try {
            auto line=std::make_unique<AssDialogue>(curdata);
            animation_group::StripForPlainCopy(c->subtitleAccess->Read(),*line);
            parsed.push_back(*line.release());
		}
		catch (...) {
			parsed.clear_and_dispose([](AssDialogue *e) { delete e; });
			return false;
		}
	}

	AssDialogue *new_active = &*parsed.begin();
	Selection new_selection;
	for (auto& line : parsed)
		new_selection.insert(&line);

	auto pos = staged.file.iterator_to(*staged.active);
	staged.file.Events.splice(pos, parsed, parsed.begin(), parsed.end());
	staged.Commit(_("paste"), AssFile::COMMIT_DIAG_ADDREM);
	staged.Select(std::move(new_selection), new_active);

	return true;
}

struct edit_line_paste final : public Command {
	CMD_NAME("edit/line/paste")
	CMD_ICON(paste_button)
	STR_MENU("&Paste Lines")
	STR_DISP("Paste Lines")
	STR_HELP("Paste subtitles")
	CMD_TYPE(COMMAND_VALIDATE)

	bool Validate(const agi::Context *) override {
		bool can_paste = false;
		if (wxTheClipboard->Open()) {
			can_paste = wxTheClipboard->IsSupported(wxDF_TEXT) || wxTheClipboard->IsSupported(wxDF_UNICODETEXT);
			wxTheClipboard->Close();
		}
		return can_paste;
	}

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		if (wxTextEntryBase *ctrl = dynamic_cast<wxTextEntryBase*>(c->parent->FindFocus())) {
			if (!try_paste_lines(c))
				ctrl->Paste();
		}
		else {
            cmd::PasteSubtitleLines(c, GetClipboard());
		}
	}
};

struct edit_line_paste_over final : public Command {
	CMD_NAME("edit/line/paste/over")
	STR_MENU("Paste Lines &Over...")
	STR_DISP("Paste Lines Over")
	STR_HELP("Paste subtitles over others")
	CMD_TYPE(COMMAND_VALIDATE)

	bool Validate(const agi::Context *c) override {
		bool can_paste = !c->selectionController->ReadSelectedSet().empty();
		if (can_paste && wxTheClipboard->Open()) {
			can_paste = wxTheClipboard->IsSupported(wxDF_TEXT) || wxTheClipboard->IsSupported(wxDF_UNICODETEXT);
			wxTheClipboard->Close();
		}
		return can_paste;
	}

	void operator()(agi::Context *c) override {
		// C1-C1c-13 (audit B6): refuse (e.g. during a comparison) before the
		// dialog, but do not hold the write lease across its modal loop. The
		// rows are staged from the live model only after the fields are chosen.
		if (!c->subtitleAccess->TryWrite()) return;
		auto data = GetClipboard();
		if (data.empty()) return;
		if (!ShowPasteOverDialog(c->parent)) return;
		const std::vector<bool> pasteOverOptions = OPT_GET("Tool/Paste Lines Over/Fields")->GetListBool();
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
        SubtitleRowListEdit staged(c);
		auto const& sel = staged.selection;
		if (!staged.active) return;

		// Only one line selected, so paste over downwards from the active line
		if (sel.size() < 2) {
			auto pos = staged.file.iterator_to(*staged.active);

			paste_lines(c, staged, true, data, [&](std::unique_ptr<AssDialogue> new_line) -> AssDialogue * {
				if (pos == staged.file.Events.end()) return nullptr;

				auto& old = *pos;
				if (paste_over(pasteOverOptions, *new_line, old))
					++pos;
				return &old;
			});
		}
		else {
			// Multiple lines selected, so paste over the selection
			auto sorted_selection = staged.SortedSelection();
			auto pos = begin(sorted_selection);
			paste_lines(c, staged, true, data, [&](std::unique_ptr<AssDialogue> new_line) -> AssDialogue * {
				if (pos == end(sorted_selection)) return nullptr;

				auto& old = **pos;
				if (paste_over(pasteOverOptions, *new_line, old))
					++pos;
				return &old;
			});
		}
	}
};

namespace {
std::string trim_text(std::string text) {
	boost::regex start(R"(^( |	|\\[nNh])+)");
	boost::regex end(R"(( |	|\\[nNh])+$)");

	text = regex_replace(text, start, "", boost::format_first_only);
	text = regex_replace(text, end, "", boost::format_first_only);
	return text;
}

void expand_times(AssDialogue *src, AssDialogue *dst) {
	dst->Start = std::min(dst->Start, src->Start);
	dst->End = std::max(dst->End, src->End);
}

bool check_start(AssDialogue *d1, AssDialogue *d2) {
	if (d1->Text.get().starts_with(d2->Text.get())) {
		d1->Text = trim_text(d1->Text.get().substr(d2->Text.get().size()));
		expand_times(d1, d2);
		return true;
	}
	return false;
}

bool check_end(AssDialogue *d1, AssDialogue *d2) {
	if (d1->Text.get().ends_with(d2->Text.get())) {
		d1->Text = trim_text(d1->Text.get().substr(0, d1->Text.get().size() - d2->Text.get().size()));
		expand_times(d1, d2);
		return true;
	}
	return false;
}

}

struct edit_line_recombine final : public validate_sel_multiple {
	CMD_NAME("edit/line/recombine")
	STR_MENU("Recom&bine Lines")
	STR_DISP("Recombine Lines")
	STR_HELP("Recombine subtitles which have been split and merged")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
        SubtitleRowListEdit staged(c);
		auto const& sel_set = staged.selection;
		if (sel_set.size() < 2) return;

		auto active_line = staged.active;

		std::vector<AssDialogue*> sel(sel_set.begin(), sel_set.end());
		boost::sort(sel, [](const AssDialogue *a, const AssDialogue *b) {
			return a->Start < b->Start;
		});

		for (auto &diag : sel)
			diag->Text = trim_text(diag->Text);

		auto end = sel.end() - 1;
		for (auto cur = sel.begin(); cur != end; ++cur) {
			auto d1 = *cur;
			auto d2 = cur + 1;

			// 1, 1+2 (or 2+1), 2 gets turned into 1, 2, 2 so kill the duplicate
			if (d1->Text == (*d2)->Text) {
				expand_times(d1, *d2);
				delete d1;
				continue;
			}

			// 1, 1+2, 1 turns into 1, 2, [empty]
			if (d1->Text.get().empty()) {
				delete d1;
				continue;
			}

			// If d2 is the last line in the selection it'll never hit the above test
			if (d2 == end && (*d2)->Text.get().empty()) {
				delete *d2;
				continue;
			}

			// 1, 1+2
			while (d2 <= end && check_start(*d2, d1))
				++d2;

			// 1, 2+1
			while (d2 <= end && check_end(*d2, d1))
				++d2;

			// 1+2, 2
			while (d2 <= end && check_end(d1, *d2))
				++d2;

			// 2+1, 2
			while (d2 <= end && check_start(d1, *d2))
				++d2;
		}

		// Remove now non-existent lines from the selection
		std::set<AssDialogue*> lines, new_sel;
		boost::copy(staged.file.Events | agi::address_of, inserter(lines, lines.begin()));
		boost::set_intersection(lines, sel_set, inserter(new_sel, new_sel.begin()));

		if (new_sel.empty())
			new_sel.insert(*lines.begin());

		// Restore selection
		if (!new_sel.count(active_line))
			active_line = *new_sel.begin();
		staged.Commit(_("combining"), AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_FULL);
		staged.Select(std::move(new_sel), active_line);
	}
};

struct edit_line_split_by_karaoke final : public validate_sel_nonempty {
	CMD_NAME("edit/line/split/by_karaoke")
	STR_MENU("Split Lines (by karaoke)")
	STR_DISP("Split Lines (by karaoke)")
	STR_HELP("Use karaoke timing to split line into multiple smaller lines")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
        SubtitleRowListEdit staged(c);
		auto sel = staged.SortedSelection();
		if (sel.empty()) return;

		std::set<AssDialogue*> new_sel;
		agi::ass::Karaoke kara;

		std::vector<std::unique_ptr<AssDialogue>> to_delete;
		for (auto line : sel) {
			SetKaraokeLine(kara, line);

			// If there aren't at least two tags there's nothing to split
			if (kara.size() < 2) continue;

			for (auto const& syl : kara) {
				auto new_line = new AssDialogue(*line);

				new_line->Start = syl.start_time;
				new_line->End = syl.start_time + syl.duration;
				new_line->Text = syl.GetText(false);

				staged.file.Events.insert(staged.file.iterator_to(*line), *new_line);

				new_sel.insert(new_line);
			}

			staged.file.Events.erase(staged.file.iterator_to(*line));
			to_delete.emplace_back(line);
		}

		if (to_delete.empty()) return;

		staged.Commit(_("splitting"), AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_FULL);

		AssDialogue *new_active = staged.active;
		if (!new_sel.count(staged.active))
			new_active = *new_sel.begin();
		staged.Select(std::move(new_sel), new_active);
	}
};

void split_lines(agi::Context *c, SubtitleRowListEdit& staged, AssDialogue *&n1, AssDialogue *&n2) {
	int pos = c->textSelectionController->GetSelectionStart();

	n1 = staged.active;
	n2 = new AssDialogue(*n1);
	staged.file.Events.insert(++staged.file.iterator_to(*n1), *n2);

	std::string orig = n1->Text;
	n1->Text = boost::trim_right_copy(orig.substr(0, pos));
	n2->Text = boost::trim_left_copy(orig.substr(pos));
}

template<typename Func>
void split_lines(agi::Context *c, Func&& set_time) {
    SubtitleRowListEdit staged(c);
	AssDialogue *n1, *n2;
	split_lines(c, staged, n1, n2);
	set_time(n1, n2);

	staged.Commit(_("split"), AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_FULL);
}

struct edit_line_split_estimate final : public validate_video_and_sel_nonempty {
	CMD_NAME("edit/line/split/estimate")
	STR_MENU("Split at cursor (estimate times)")
	STR_DISP("Split at cursor (estimate times)")
	STR_HELP("Split the current line at the cursor, dividing the original line's duration between the new ones")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		split_lines(c, [](AssDialogue *n1, AssDialogue *n2) {
			size_t len = n1->Text.get().size() + n2->Text.get().size();
			if (!len) return;
			double splitPos = double(n1->Text.get().size()) / len;
			n2->Start = n1->End = (int)((n1->End - n1->Start) * splitPos) + n1->Start;
		});
	}
};

struct edit_line_split_preserve final : public validate_sel_nonempty {
	CMD_NAME("edit/line/split/preserve")
	STR_MENU("Split at cursor (preserve times)")
	STR_DISP("Split at cursor (preserve times)")
	STR_HELP("Split the current line at the cursor, setting both lines to the original line's times")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		split_lines(c, [](AssDialogue *, AssDialogue *) { });
	}
};

struct edit_line_split_video final : public validate_video_and_sel_nonempty {
	CMD_NAME("edit/line/split/video")
	STR_MENU("Split at cursor (at video frame)")
	STR_DISP("Split at cursor (at video frame)")
	STR_HELP("Split the current line at the cursor, dividing the line's duration at the current video frame")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		split_lines(c, [&](AssDialogue *n1, AssDialogue *n2) {
			int cur_frame = mid(
				c->videoController->FrameAtTime(n1->Start, agi::vfr::START),
				c->videoController->GetFrameN(),
				c->videoController->FrameAtTime(n1->End, agi::vfr::END));
			n1->End = n2->Start = c->videoController->TimeAtFrame(cur_frame, agi::vfr::END);
		});
	}
};

struct edit_redo final : public Command {
	CMD_NAME("edit/redo")
	CMD_ICON(redo_button)
	STR_HELP("Redo last undone action")
	CMD_TYPE(COMMAND_VALIDATE | COMMAND_DYNAMIC_NAME)

	wxString StrMenu(const agi::Context *c) const override {
		return c->subsController->IsRedoStackEmpty() ?
			_("Nothing to &redo") :
			fmt_tl("&Redo %s", c->subsController->GetRedoDescription());
	}
	wxString StrDisplay(const agi::Context *c) const override {
		return c->subsController->IsRedoStackEmpty() ?
			_("Nothing to redo") :
			fmt_tl("Redo %s", c->subsController->GetRedoDescription());
	}

	bool Validate(const agi::Context *c) override {
		return !c->subsController->IsRedoStackEmpty();
	}

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		c->subsController->Redo();
	}
};

struct edit_undo final : public Command {
	CMD_NAME("edit/undo")
	CMD_ICON(undo_button)
	STR_HELP("Undo last action")
	CMD_TYPE(COMMAND_VALIDATE | COMMAND_DYNAMIC_NAME)

	wxString StrMenu(const agi::Context *c) const override {
		return c->subsController->IsUndoStackEmpty() ?
			_("Nothing to &undo") :
			fmt_tl("&Undo %s", c->subsController->GetUndoDescription());
	}
	wxString StrDisplay(const agi::Context *c) const override {
		return c->subsController->IsUndoStackEmpty() ?
			_("Nothing to undo") :
			fmt_tl("Undo %s", c->subsController->GetUndoDescription());
	}

	bool Validate(const agi::Context *c) override {
		return !c->subsController->IsUndoStackEmpty();
	}

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		c->subsController->Undo();
	}
};


// Swap parameter objects to retain the exact coordinate strings and move times.
bool reverse_move_paths(AssDialogue *line, bool apply) {
    if (!line) return false;
    auto blocks = line->ParseTags();
    bool found = false;
    for (auto const& block : blocks) {
        if (block->GetType() != AssBlockType::OVERRIDE) continue;
        auto over = static_cast<AssDialogueBlockOverride*>(block.get());
        for (auto& tag : over->Tags) {
            if (tag.Name != "\\move" || tag.Params.size() != 6
                || std::any_of(tag.Params.begin(), tag.Params.begin() + 4,
                    [](auto const& p) { return p.omitted; })
                || tag.Params[4].omitted != tag.Params[5].omitted)
                continue;
            if (!apply) return true;
            std::swap(tag.Params[0], tag.Params[2]);
            std::swap(tag.Params[1], tag.Params[3]);
            found = true;
        }
    }
    if (!found) return false;
    auto original = line->Text;
    line->UpdateText(blocks);
    return line->Text != original;
}

struct edit_line_reverse_move final : public Command {
    CMD_NAME("edit/line/reverse_move")
    CMD_TYPE(COMMAND_VALIDATE)
    STR_MENU("Reverse Move Path")
    STR_DISP("Reverse Move Path")
    STR_HELP("Swap the active line's move start and end positions, keeping its movement times")
    bool Validate(const agi::Context *c) override {
        auto const* active_row = c->selectionController->ReadActiveLine();
        if (!active_row) return false; // C1-C1c-14 (audit C7)
        AssDialogue candidate(static_cast<AssDialogueBase const&>(*active_row));
        return reverse_move_paths(&candidate, false);
    }
    void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
        auto const* active_row = c->selectionController->ReadActiveLine();
        if (!active_row) return; // C1-C1c-14 (audit C7)
        AssDialogue candidate(static_cast<AssDialogueBase const&>(*active_row));
        auto line = &candidate;
        if (reverse_move_paths(line, true)) {
            auto edit=c->subtitleAccess->Edit(edit_scope->Lease());edit.UpdateRows({candidate});
            edit.Commit(_("reverse move path"), AssFile::COMMIT_DIAG_TEXT, -1, line->Id);
        }
    }
};

struct edit_bind_subtitles final : public Command {
    CMD_NAME("subtitle/bind")
    CMD_TYPE(COMMAND_VALIDATE)
    STR_MENU("Bind Subtitles")
    STR_DISP("Bind Subtitles")
    STR_HELP("Bind selected subtitles into a persistent multi-selection group")
    bool Validate(const agi::Context *c) override {
        auto const& selection = c->selectionController->ReadSelectedSet();
        if (selection.size() < 2) return false;
        std::string group;
        for (auto line : selection) {
            auto current = GetSubtitleBinding(c->subtitleAccess->Read(), *line);
            if (current.empty()) return true;
            if (group.empty()) group = std::move(current);
            else if (group != current) return true;
        }
        return false;
    }
    void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return; BindSelectedSubtitles(c); }
};

struct edit_unbind_subtitles final : public Command {
    CMD_NAME("subtitle/unbind")
    CMD_TYPE(COMMAND_VALIDATE)
    STR_MENU("Unbind Subtitles")
    STR_DISP("Unbind Subtitles")
    STR_HELP("Remove the selected subtitles from their binding groups")
    bool Validate(const agi::Context *c) override {
        auto const& selection = c->selectionController->ReadSelectedSet();
        return std::any_of(selection.begin(), selection.end(), [&](auto line) { return !GetSubtitleBinding(c->subtitleAccess->Read(), *line).empty(); });
    }
    void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return; UnbindSelectedSubtitles(c); }
};

struct animation_editor final : public Command {
    CMD_NAME("animation/editor")
    STR_MENU("Subtitle Animation Editor...")
    STR_DISP("Subtitle Animation Editor")
    STR_HELP("Open the shared subtitle tracks, real video preview and basic fade controls")
    void operator()(agi::Context* c) override {
        if(c->dialog->Get<DialogDetachedVideo>()) {
            wxMessageBox("Close the detached video window before opening the animation editor.","Subtitle Animation Editor",wxOK|wxICON_INFORMATION,c->parent);
            return;
        }
        try { c->dialog->ShowModal<DialogAnimationEditor>(c); }
        catch(std::exception const& e) {
            wxMessageBox(wxString::FromUTF8(e.what()),"Subtitle Animation Editor",wxOK|wxICON_INFORMATION,c->parent);
        }
    }
};
struct validate_animation_group : public validate_sel_nonempty {
    bool Validate(const agi::Context* c) override {
        auto const& selected=c->selectionController->ReadSelectedSet();
        if(selected.empty()) return false;
        for(auto row:selected) {
            auto extras=c->subtitleAccess->Read().GetExtradata(row->ExtradataIds);
            if(std::none_of(extras.begin(),extras.end(),[](auto const& e) {
                return e.key=="fx.animation.group" || e.key=="fx.animation.source" || e.key=="fx.animation.output";
            })) return false;
        }
        return true;
    }
};
struct animation_group_disable final : public validate_animation_group {
    CMD_NAME("animation/group/disable")
    STR_MENU("Disable Animation Group")
    STR_DISP("Disable Animation Group")
    STR_HELP("Restore the group's original subtitles and remove only its generated output")
    void operator()(agi::Context* c) override { animation_group::ApplySelected(c,animation_group::Operation::Disable); }
};
struct animation_group_migrate final : public validate_animation_group {
    CMD_NAME("animation/group/migrate")
    STR_MENU("Migrate Animation Group")
    STR_DISP("Migrate Animation Group")
    STR_HELP("Validate and migrate the selected animation groups to storage version 2")
    void operator()(agi::Context* c) override { animation_group::ApplySelected(c,animation_group::Operation::Migrate); }
};
struct animation_preset_fade final : public validate_sel_nonempty {
    CMD_NAME("animation/preset/fade")
    STR_MENU("Apply Fade Preset")
    STR_DISP("Apply Fade Preset")
    STR_HELP("Create an editable fade animation group for each selected Dialogue subtitle")
    bool Validate(const agi::Context* c) override {
        if(!validate_sel_nonempty::Validate(c)) return false;
        auto const& file=c->subtitleAccess->Read();
        for(auto row:c->selectionController->ReadSelectedSet()) {
            auto extras=file.GetExtradata(row->ExtradataIds);
            if(row->Comment || std::any_of(extras.begin(),extras.end(),[](auto const& e) {
                return e.key=="fx.animation.group" || e.key=="fx.animation.source" || e.key=="fx.animation.output";
            })) return false;
        }
        return true;
    }
    void operator()(agi::Context* c) override { animation_group::ApplySelected(c,animation_group::Operation::Generate); }
};
struct animation_group_regenerate final : public validate_animation_group {
    CMD_NAME("animation/group/regenerate")
    STR_MENU("Regenerate Animation Group")
    STR_DISP("Regenerate Animation Group")
    STR_HELP("Regenerate output from a supported pinned builtin animation preset")
    void operator()(agi::Context* c) override { animation_group::ApplySelected(c,animation_group::Operation::Regenerate); }
};
struct animation_group_enable final : public validate_animation_group {
    CMD_NAME("animation/group/enable")
    STR_MENU("Enable Animation Group")
    STR_DISP("Enable Animation Group")
    STR_HELP("Enable a disabled supported builtin animation group and regenerate its output")
    void operator()(agi::Context* c) override { animation_group::ApplySelected(c,animation_group::Operation::Enable); }
};

struct edit_revert final : public Command {
	CMD_NAME("edit/revert")
	STR_DISP("Revert")
	STR_MENU("Revert")
	STR_HELP("Revert the active line to its initial state (shown in the upper editor)")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		auto const* active_row = c->selectionController->ReadActiveLine();
		if (!active_row) return; // C1-C1c-14 (audit C7)
		AssDialogue candidate(static_cast<AssDialogueBase const&>(*active_row));
        auto line = &candidate;
		line->Text = c->initialLineState->GetInitialText();
		auto edit=c->subtitleAccess->Edit(edit_scope->Lease());edit.UpdateRows({candidate});
        edit.Commit(_("revert line"), AssFile::COMMIT_DIAG_TEXT, -1, line->Id);
	}
};

struct edit_clear final : public Command {
	CMD_NAME("edit/clear")
	STR_DISP("Clear")
	STR_MENU("Clear")
	STR_HELP("Clear the current line's text")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		auto const* active_row = c->selectionController->ReadActiveLine();
		if (!active_row) return; // C1-C1c-14 (audit C7)
		AssDialogue candidate(static_cast<AssDialogueBase const&>(*active_row));
        auto line = &candidate;
		line->Text = "";
		auto edit=c->subtitleAccess->Edit(edit_scope->Lease());edit.UpdateRows({candidate});
        edit.Commit(_("clear line"), AssFile::COMMIT_DIAG_TEXT, -1, line->Id);
	}
};

std::string get_text(AssDialogueBlock &d) { return d.GetText(); }
struct edit_clear_text final : public Command {
	CMD_NAME("edit/clear/text")
	STR_DISP("Clear Text")
	STR_MENU("Clear Text")
	STR_HELP("Clear the current line's text, leaving override tags")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		auto const* active_row = c->selectionController->ReadActiveLine();
		if (!active_row) return; // C1-C1c-14 (audit C7)
		AssDialogue candidate(static_cast<AssDialogueBase const&>(*active_row));
        auto line = &candidate;
		auto blocks = line->ParseTags();
		line->Text = join(blocks
			| indirected
			| filtered([](AssDialogueBlock const& b) { return b.GetType() != AssBlockType::PLAIN; })
			| transformed(get_text),
			"");
		auto edit=c->subtitleAccess->Edit(edit_scope->Lease());edit.UpdateRows({candidate});
        edit.Commit(_("clear line"), AssFile::COMMIT_DIAG_TEXT, -1, line->Id);
	}
};

struct edit_insert_original final : public Command {
	CMD_NAME("edit/insert_original")
	STR_DISP("Insert Original")
	STR_MENU("Insert Original")
	STR_HELP("Insert the original line text at the cursor")

	void operator()(agi::Context *c) override {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
		auto const* active_row = c->selectionController->ReadActiveLine();
		if (!active_row) return; // C1-C1c-14 (audit C7)
		AssDialogue candidate(static_cast<AssDialogueBase const&>(*active_row));
        auto line = &candidate;
		int sel_start = c->textSelectionController->GetSelectionStart();
		int sel_end = c->textSelectionController->GetSelectionEnd();

		line->Text = line->Text.get().substr(0, sel_start) + c->initialLineState->GetInitialText() + line->Text.get().substr(sel_end);
		auto edit=c->subtitleAccess->Edit(edit_scope->Lease());edit.UpdateRows({candidate});
        edit.Commit(_("insert original"), AssFile::COMMIT_DIAG_TEXT, -1, line->Id);
	}
};

}

namespace cmd {
    void PasteSubtitleLines(agi::Context* c, std::string const& data) {
        auto edit_scope = c->subtitleAccess->TryWrite();
        if (!edit_scope) return;
        SubtitleRowListEdit staged(c);
        auto pos = staged.file.iterator_to(*staged.active);
        paste_lines(c, staged, false, data, [&](std::unique_ptr<AssDialogue> line) {
            staged.file.Events.insert(pos, *line);
            return line.release();
        });
    }
	void init_edit() {
		reg(std::make_unique<edit_complete>());
		reg(std::make_unique<edit_time_unit_time>());
		reg(std::make_unique<edit_time_unit_frame>());
		reg(std::make_unique<edit_color_primary>());
		reg(std::make_unique<edit_color_secondary>());
		reg(std::make_unique<edit_color_outline>());
		reg(std::make_unique<edit_color_shadow>());
		reg(std::make_unique<edit_font>());
		reg(std::make_unique<edit_find_replace>());
		reg(std::make_unique<edit_line_copy>());
		reg(std::make_unique<edit_line_cut>());
		reg(std::make_unique<edit_line_delete>());
		reg(std::make_unique<edit_line_duplicate>());
		reg(std::make_unique<edit_line_duplicate_shift>());
		reg(std::make_unique<edit_line_duplicate_shift_back>());
		reg(std::make_unique<edit_line_join_as_karaoke>());
		reg(std::make_unique<edit_line_join_concatenate>());
		reg(std::make_unique<edit_line_join_keep_first>());
		reg(std::make_unique<edit_line_paste>());
		reg(std::make_unique<edit_line_paste_over>());
		reg(std::make_unique<edit_line_recombine>());
		reg(std::make_unique<edit_line_split_by_karaoke>());
		reg(std::make_unique<edit_line_split_estimate>());
		reg(std::make_unique<edit_line_split_preserve>());
		reg(std::make_unique<edit_line_split_video>());
		reg(std::make_unique<edit_style_bold>());
		reg(std::make_unique<edit_style_italic>());
		reg(std::make_unique<edit_style_underline>());
		reg(std::make_unique<edit_style_strikeout>());
		reg(std::make_unique<edit_redo>());
		reg(std::make_unique<edit_undo>());
		reg(std::make_unique<edit_revert>());
		reg(std::make_unique<edit_bind_subtitles>());
		reg(std::make_unique<edit_unbind_subtitles>());
        reg(std::make_unique<animation_group_disable>());
        reg(std::make_unique<animation_editor>());
        reg(std::make_unique<animation_group_migrate>());
        reg(std::make_unique<animation_preset_fade>());
        reg(std::make_unique<animation_group_regenerate>());
        reg(std::make_unique<animation_group_enable>());
		reg(std::make_unique<edit_line_reverse_move>());
		reg(std::make_unique<edit_insert_original>());
		reg(std::make_unique<edit_clear>());
		reg(std::make_unique<edit_clear_text>());
	}
}
