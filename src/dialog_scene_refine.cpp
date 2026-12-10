// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#include "dialog_scene_refine.h"
#include "async_video_provider.h"
#include "audio_controller.h"
#include "audio_provider_factory.h"
#include "compat.h"
#include "dialog_progress.h"
#include "include/aegisub/context.h"
#include "include/aegisub/video_provider.h"
#include "options.h"
#include "project.h"
#include "scene_detect.h"
#include "selection_controller.h"
#include "time_range.h"
#include "transcribe_local.h"
#include "transcribe_models.h"
#include "video_controller.h"
#include "video_provider_manager.h"
#include <libaegisub/audio/provider.h>
#include <libaegisub/audio/resample.h>
#include <libaegisub/background_runner.h>
#include <libaegisub/fs.h>
#include <libaegisub/log.h>
#include <libaegisub/path.h>
#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <thread>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dialog.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>

bool ApplySceneRefinements(SubtitleProjectAccess::Interaction& edit, scene_refine::Plan const& plan,
    std::set<size_t> const& choices, wxString& error) {
    error.clear();
    if (!edit.Current()) { error = _("The subtitles changed. Analyse again before applying."); return false; }
    std::string why;
    auto values = scene_refine::Selected(plan, choices, why);
    if (!why.empty()) { error = wxGetTranslation(to_wx(why)); return false; }
    if (values.empty()) return true;
    edit.UpdateRows(values);
    edit.Commit(_("refine timing at scene changes"), AssFile::COMMIT_DIAG_TIME);
    return true;
}
namespace {
std::string Fingerprint(agi::fs::path const& file) {
    std::string key = file.string();
    if (agi::fs::FileExists(file)) key += "|" + std::to_string(agi::fs::Size(file)) + "|" +
        std::to_string(static_cast<long long>(agi::fs::ModifiedTime(file).time_since_epoch().count()));
    return key;
}
agi::fs::path MeasuresPath(std::string const& video_key, int band) {
    char name[48];
    auto key = video_key + "|cells4|band" + std::to_string(band);
    snprintf(name, sizeof name, "%016zx.measures", std::hash<std::string>{}(key));
    return config::path->Decode("?user/scenes/") / name;
}

// Owns no live editor object: its source is an independently opened decoder.
class AudioSlice final : public agi::AudioProvider {
    agi::AudioProvider const& source;
    int64_t offset;
    void FillBuffer(void *buffer, int64_t start, int64_t count) const override { source.GetAudio(buffer, offset + start, count); }
public:
    AudioSlice(agi::AudioProvider const& source, int start, int end) : source(source) {
        sample_rate = source.GetSampleRate(); channels = source.GetChannels();
        bytes_per_sample = source.GetBytesPerSample(); float_samples = source.AreSamplesFloat();
        offset = static_cast<int64_t>(start) * sample_rate / 1000;
        num_samples = std::min(source.GetNumSamples(), static_cast<int64_t>(end) * sample_rate / 1000) - offset;
        decoded_samples = num_samples;
    }
};
class SceneRefineDialog final : public wxDialog {
    agi::Context *c;
    wxChoice *scope;
    wxCheckBox *voice;
    wxSpinCtrl *earlier_start, *later_start, *earlier_end, *later_end;
    wxListCtrl *list;
    wxStaticText *status;
    wxButton *apply, *play;
    std::optional<SubtitleProjectAccess::Interaction> interaction;
    std::unique_ptr<AssFile> snapshot;
    scene_refine::Plan plan;
    agi::fs::path video_name, audio_name;
    std::string video_key, audio_key, voice_key;
    uint64_t metadata_revision = 0;
    bool filling = false, dirty = true;
    std::map<std::pair<int, int>, std::vector<transcribe::VoiceInterval>> voice_cache;

    void Invalidate() { dirty = true; apply->Enable(false); }
    bool Current() const {
        return !dirty && interaction && interaction->Current() &&
            metadata_revision == c->subtitleAccess->MetadataRevision() &&
            video_name == c->project->VideoName() && audio_name == c->project->AudioName();
    }
    std::set<size_t> Choices() const {
        std::set<size_t> choices;
        for (long i = 0; i < list->GetItemCount(); ++i) if (list->IsItemChecked(i)) choices.insert(static_cast<size_t>(i));
        return choices;
    }
    void RefreshApply() {
        std::string error;
        auto selected = Choices();
        scene_refine::Selected(plan, selected, error);
        apply->Enable(Current() && !selected.empty() && error.empty());
        if (!error.empty()) status->SetLabel(wxGetTranslation(to_wx(error)));
    }
    void Fill() {
        filling = true; list->DeleteAllItems();
        int ready = 0, review = 0, kept = 0;
        for (auto const& change : plan.changes) {
            long i = list->InsertItem(list->GetItemCount(), wxString::Format("%d", change.row + 1));
            list->SetItem(i, 1, to_wx(agi::Time(change.start).GetAssFormatted()) + " → " + to_wx(agi::Time(change.end).GetAssFormatted()));
            list->SetItem(i, 2, to_wx(agi::Time(change.new_start).GetAssFormatted()) + " → " + to_wx(agi::Time(change.new_end).GetAssFormatted()));
            list->SetItem(i, 3, wxString::Format("%+d / %+d ms", change.new_start - change.start, change.new_end - change.end));
            list->SetItem(i, 4, wxGetTranslation(to_wx(scene_refine::Explain(change.reason))));
            list->SetItem(i, 5, to_wx(change.text));
            bool checked = change.Selectable() && change.state == scene_refine::State::Ready;
            list->CheckItem(i, checked);
            if (checked) ++ready; else if (change.Selectable()) ++review; else ++kept;
        }
        filling = false;
        status->SetLabel(wxString::Format(_("Suggested: %d; review: %d; kept: %d. Nothing changes until Apply."), ready, review, kept));
        RefreshApply();
    }
    std::vector<scene_refine::Cut> Detect(scene_detect::Params const& params, int band) {
        auto cache = MeasuresPath(video_key, band);
        auto measures = scene_detect::LoadMeasures(cache);
        if (measures.flash_span != params.flash_span || measures.diffs.size() != static_cast<size_t>(plan.frame_count)) measures = {};
        if (measures.empty()) {
            DialogProgress progress(this, _("Refine timing at scene changes"), _("Reading every frame of the video..."));
            std::vector<std::unique_ptr<VideoProvider>> providers;
            std::vector<VideoProvider*> readers;
            auto open = [&] {
                providers.push_back(VideoProviderFactory::GetProvider(video_name, snapshot->GetYCbCrMatrix(), &progress, false));
                providers.back()->ScaleDownForAnalysis(scene_detect::analysis_width);
                readers.push_back(providers.back().get());
            };
            open();
            if (readers[0]->GetFrameCount() != plan.frame_count) throw agi::EnvironmentError(from_wx(_("The video changed. Reload it before analysing.")));
            int parts = std::clamp(std::min(static_cast<int>(std::thread::hardware_concurrency()) - 1,
                plan.frame_count / scene_detect::min_part_frames), 1, 4);
            while (static_cast<int>(readers.size()) < parts) open();
            progress.Run([&](agi::ProgressSink *ps) {
                auto area = scene_detect::WithoutSubtitles(scene_detect::FindPicture(*readers[0]), band);
                measures = scene_detect::Measure(readers, ps, params.flash_span, area);
                if (ps->IsCancelled()) throw agi::UserCancelException("cancelled");
            });
            if (measures.empty()) throw agi::UserCancelException("cancelled");
            try { agi::fs::CreateDirectory(cache.parent_path()); scene_detect::SaveMeasures(cache, measures); }
            catch (agi::Exception const& e) { LOG_W("scene/refine/cache") << e.GetMessage(); }
        }
        auto frames = scene_detect::Cuts(measures, params);
        auto transitions = params.gradual ? scene_detect::FindTransitions(measures, params) : std::vector<scene_detect::Transition>();
        std::vector<scene_refine::Cut> cuts;
        for (int frame : frames) if (frame > 0 && frame < plan.frame_count) {
            bool hard = std::none_of(transitions.begin(), transitions.end(), [&](auto const& t) { return t.frame == frame; });
            cuts.push_back({frame, hard});
        }
        return cuts;
    }
    scene_refine::Speech Speech(scene_refine::Plan const& initial) {
        scene_refine::Speech speech;
        auto folder = OPT_GET("Tool/Transcribe/Local/Model Folder")->GetString();
        auto model = OPT_GET("Tool/Transcribe/Local/Model")->GetString();
        auto vad = transcribe::FindVad(folder.empty() ? transcribe::ModelFolder() : agi::fs::path(folder), model);
        if (!voice->IsChecked() || audio_name.empty() || vad.empty() || !transcribe::CanRunLocal()) return speech;
        auto key = audio_key + "|" + Fingerprint(vad);
        if (key != voice_key) { voice_cache.clear(); voice_key = key; }
        std::vector<scene_refine::Interval> windows;
        for (auto const& change : initial.changes) if (change.Selectable()) {
            if (change.start != change.new_start) windows.push_back({std::max(0, std::min(change.start, change.new_start) - 2000), std::max(change.start, change.new_start) + 2000});
            if (change.end != change.new_end) windows.push_back({std::max(0, std::min(change.end, change.new_end) - 2000), std::max(change.end, change.new_end) + 2000});
        }
        if (windows.empty()) return speech;
        std::sort(windows.begin(), windows.end(), [](auto a, auto b) { return a.start < b.start; });
        std::vector<scene_refine::Interval> merged;
        for (auto w : windows) {
            if (!merged.empty() && w.start <= merged.back().end) merged.back().end = std::max(merged.back().end, w.end);
            else merged.push_back(w);
        }
        DialogProgress progress(this, _("Protect spoken words"), _("Checking voice activity near proposed boundaries..."));
        // An independent provider, so changing or closing the editor's audio
        // cannot destroy anything a worker is reading.
        auto audio = GetAudioProvider(audio_name, *config::path, &progress, false);
        int length = static_cast<int>(audio->GetNumSamples() * 1000 / audio->GetSampleRate());
        progress.Run([&](agi::ProgressSink *ps) {
            for (size_t i = 0; i < merged.size(); ++i) {
                for (int start = merged[i].start; start < std::min(length, merged[i].end);) {
                    int end = std::min({length, merged[i].end, start + 30000});
                    if (ps->IsCancelled()) throw agi::UserCancelException("cancelled");
                    auto range = std::pair{start, end};
                    auto found = voice_cache.find(range);
                    if (found == voice_cache.end()) {
                        AudioSlice slice(*audio, start, end);
                        auto samples = agi::ResampleToFloat(slice, 16000, ps);
                        auto voiced = transcribe::DetectVoice(vad, samples, ps);
                        found = voice_cache.emplace(range, std::move(voiced)).first;
                    }
                    speech.coverage.push_back({start == 0 ? 0 : start + 500, end == length ? end : end - 500});
                    for (auto v : found->second) speech.voice.push_back({v.start + start, v.end + start});
                    if (end >= std::min(length, merged[i].end)) break;
                    start = end - 1000;
                }
                ps->SetProgress(i + 1, merged.size());
            }
        });
        std::sort(speech.coverage.begin(), speech.coverage.end(), [](auto a, auto b) { return a.start < b.start; });
        std::vector<scene_refine::Interval> coverage;
        for (auto w : speech.coverage) {
            if (!coverage.empty() && w.start <= coverage.back().end) coverage.back().end = std::max(coverage.back().end, w.end);
            else coverage.push_back(w);
        }
        speech.coverage = std::move(coverage);
        return speech;
    }
    void Analyse() {
        Invalidate(); interaction.reset(); list->DeleteAllItems(); plan = {};
        try {
            std::vector<int> ids;
            for (auto const& row : c->subtitleAccess->Read().Events) ids.push_back(row.Id);
            interaction = c->subtitleAccess->TryBeginInteraction(ids);
            if (!interaction) { status->SetLabel(_("The document is busy. Try again after the current edit.")); return; }
            snapshot = c->subtitleAccess->Snapshot();
            video_name = c->project->VideoName(); audio_name = c->project->AudioName();
            video_key = Fingerprint(video_name); audio_key = Fingerprint(audio_name);
            metadata_revision = c->subtitleAccess->MetadataRevision();
            auto fps = c->project->Timecodes();
            plan.frame_count = c->project->VideoProvider()->GetFrameCount();
            std::set<int> targets;
            if (scope->GetSelection() == 1) for (auto const& row : snapshot->Events) targets.insert(row.Id);
            else for (auto row : c->selectionController->ReadSelectedLines()) targets.insert(row->Id);
            scene_refine::Options options;
            options.distances = {later_start->GetValue(), earlier_start->GetValue(), later_end->GetValue(), earlier_end->GetValue()};
            options.checks.min_duration = OPT_GET("Timing/Check/Min Duration")->GetInt();
            options.checks.min_gap = OPT_GET("Timing/Check/Min Gap")->GetInt();
            options.checks.cps_error = OPT_GET("Subtitle/Character Counter/CPS Error Threshold")->GetInt();
            options.checks.ignore_whitespace = OPT_GET("Subtitle/Character Counter/Ignore Whitespace")->GetBool();
            options.checks.ignore_punctuation = OPT_GET("Subtitle/Character Counter/Ignore Punctuation")->GetBool();
            auto params = scene_detect::ForSensitivity(OPT_GET("Tool/Scene Detection/Sensitivity")->GetInt());
            params.gradual = OPT_GET("Tool/Scene Detection/Gradual")->GetBool();
            int band = std::clamp(static_cast<int>(OPT_GET("Tool/Scene Detection/Subtitle Band")->GetInt()), 0, 50);
            auto cuts = Detect(params, band);
            auto compute = [&](scene_refine::Speech const& evidence) {
                scene_refine::Plan result;
                DialogProgress progress(this, _("Refine timing at scene changes"), _("Evaluating subtitle boundaries..."));
                progress.Run([&](agi::ProgressSink *ps) {
                    result = scene_refine::Prepare(*snapshot, targets, cuts, plan.frame_count, fps, options, evidence, [ps] { return ps->IsCancelled(); });
                });
                return result;
            };
            auto initial = compute({});
            scene_refine::Speech speech;
            wxString audio_warning;
            try { speech = Speech(initial); }
            catch (agi::UserCancelException const&) { throw; }
            catch (agi::Exception const& e) { audio_warning = to_wx(e.GetMessage()); }
            plan = compute(speech);
            dirty = false;
            Fill();
            if (!audio_warning.empty()) status->SetLabel(_("Audio could not be verified; all suggestions need review.") + " " + audio_warning);
            if (!Current()) { status->SetLabel(_("The subtitles or media changed. Analyse again before applying.")); apply->Enable(false); }
        }
        catch (agi::UserCancelException const&) { interaction.reset(); status->SetLabel(_("Analysis cancelled. Subtitles were kept.")); }
        catch (agi::Exception const& e) { interaction.reset(); status->SetLabel(to_wx(e.GetMessage())); }
        catch (std::exception const& e) { interaction.reset(); status->SetLabel(to_wx(e.what())); }
    }
public:
    SceneRefineDialog(agi::Context *context) : wxDialog(context->parent, -1, _("Refine timing at scene changes"), wxDefaultPosition,
        wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER), c(context) {
        auto body = new wxBoxSizer(wxVERTICAL);
        auto top = new wxBoxSizer(wxHORIZONTAL);
        scope = new wxChoice(this, -1);
        scope->Append(_("Selected lines")); scope->Append(_("All dialogue lines")); scope->SetSelection(0);
        top->Add(scope, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(12));
        voice = new wxCheckBox(this, -1, _("Protect speech with the local VAD model"));
        voice->SetValue(transcribe::CanRunLocal()); voice->Enable(transcribe::CanRunLocal());
        top->Add(voice, 1, wxALIGN_CENTER_VERTICAL);
        auto analyse = new wxButton(this, -1, _("Analyse")); analyse->SetName("scene_refine.analyse"); top->Add(analyse);
        body->Add(top, 0, wxEXPAND | wxALL, FromDIP(10));
        auto limits = new wxFlexGridSizer(1, 8, FromDIP(6), FromDIP(6));
        auto distances = KeyframeSnapThresholds::FromSceneSnap();
        auto number = [&](wxString label, int value) {
            limits->Add(new wxStaticText(this, -1, label), 0, wxALIGN_CENTER_VERTICAL);
            auto input = new wxSpinCtrl(this, -1); input->SetRange(0, 10000); input->SetValue(value); limits->Add(input);
            return input;
        };
        earlier_start = number(_("Start earlier (ms)"), distances.after_start);
        later_start = number(_("Start later (ms)"), distances.before_start);
        earlier_end = number(_("End earlier (ms)"), distances.after_end);
        later_end = number(_("End later (ms)"), distances.before_end);
        body->Add(limits, 0, wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
        list = new wxListCtrl(this, -1, wxDefaultPosition, FromDIP(wxSize(1040, 350)), wxLC_REPORT | wxLC_SINGLE_SEL);
        list->SetName("scene_refine.results");
        list->EnableCheckBoxes();
        const wxString columns[] = {_("Line"), _("Original time"), _("Proposed time"), _("Change"), _("Reason"), _("Text")};
        const int widths[] = {60, 200, 200, 145, 340, 240};
        for (int i = 0; i < 6; ++i) list->InsertColumn(i, columns[i], wxLIST_FORMAT_LEFT, FromDIP(widths[i]));
        body->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(10));
        status = new wxStaticText(this, -1, _("Analyse to preview changes. Subtitle text and existing lines are preserved."));
        body->Add(status, 0, wxEXPAND | wxALL, FromDIP(10));
        auto buttons = new wxBoxSizer(wxHORIZONTAL);
        play = new wxButton(this, -1, _("Play selected passage")); play->Enable(c->project->AudioProvider() != nullptr);
        buttons->Add(play); buttons->AddStretchSpacer();
        apply = new wxButton(this, wxID_APPLY, _("Apply selected changes")); apply->Enable(false);
        buttons->Add(apply, 0, wxRIGHT, FromDIP(8)); buttons->Add(new wxButton(this, wxID_CANCEL, _("Close")));
        body->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(10));
        SetSizerAndFit(body); SetMinSize(FromDIP(wxSize(900, 480))); CentreOnParent();
        analyse->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Analyse(); });
        scope->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { Invalidate(); });
        voice->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Invalidate(); });
        for (auto input : {earlier_start, later_start, earlier_end, later_end}) {
            input->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) { Invalidate(); });
            input->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Invalidate(); });
        }
        auto checked = [this](wxListEvent& e) {
            if (filling) return;
            auto i = static_cast<size_t>(e.GetIndex());
            if (i < plan.changes.size() && !plan.changes[i].Selectable() && list->IsItemChecked(e.GetIndex())) {
                filling = true; list->CheckItem(e.GetIndex(), false); filling = false;
            }
            RefreshApply();
        };
        list->Bind(wxEVT_LIST_ITEM_CHECKED, checked); list->Bind(wxEVT_LIST_ITEM_UNCHECKED, checked);
        list->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& e) {
            auto i = static_cast<size_t>(e.GetIndex());
            if (i < plan.changes.size()) c->videoController->JumpToTime(plan.changes[i].new_start);
        });
        play->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            auto i = list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
            if (i < 0 || static_cast<size_t>(i) >= plan.changes.size() || !c->project->AudioProvider()) return;
            auto const& row = plan.changes[i];
            c->audioController->PlayRange(TimeRange(std::max(0, row.new_start - 300), row.new_end + 300));
        });
        apply->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            try {
                if (!Current() || Fingerprint(video_name) != video_key || Fingerprint(audio_name) != audio_key) {
                    Invalidate(); status->SetLabel(_("The subtitles or media changed. Analyse again before applying.")); return;
                }
                wxString error;
                if (!ApplySceneRefinements(*interaction, plan, Choices(), error)) { status->SetLabel(error); RefreshApply(); return; }
                OPT_SET("Timing/Scene Snap/Start Earlier")->SetInt(earlier_start->GetValue());
                OPT_SET("Timing/Scene Snap/Start Later")->SetInt(later_start->GetValue());
                OPT_SET("Timing/Scene Snap/End Earlier")->SetInt(earlier_end->GetValue());
                OPT_SET("Timing/Scene Snap/End Later")->SetInt(later_end->GetValue());
                EndModal(wxID_OK);
            }
            catch (agi::Exception const& e) { Invalidate(); status->SetLabel(to_wx(e.GetMessage())); }
            catch (std::exception const& e) { Invalidate(); status->SetLabel(to_wx(e.what())); }
        });
        Bind(wxEVT_IDLE, [this](wxIdleEvent& e) {
            if (interaction && !dirty && !Current()) { Invalidate(); status->SetLabel(_("The subtitles or media changed. Analyse again before applying.")); }
            e.Skip();
        });
    }
};
}
void ShowSceneRefinementDialog(agi::Context *c) { SceneRefineDialog(c).ShowModal(); }
