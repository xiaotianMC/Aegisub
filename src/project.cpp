// Copyright (c) 2014, Thomas Goyne <plorkyeran@aegisub.org>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#include "project.h"
#include "subtitle_project_access.h"

#include "ass_dialogue.h"
#include "ass_file.h"
#include "async_video_provider.h"
#include "audio_controller.h"
#include "audio_provider_factory.h"
#include "base_grid.h"
#include "charset_detect.h"
#include "audio_provider_factory.h"
#include "compat.h"
#include "dialog_progress.h"
#include "dialogs.h"
#include "format.h"
#include "include/aegisub/context.h"
#include "workbench_editor.h"
#include "include/aegisub/video_provider.h"
#include "mkv_wrap.h"
#include "options.h"
#include "provider_file_formats.h"
#include "selection_controller.h"
#include "subs_controller.h"
#include "utils.h"
#include "video_controller.h"
#include "workspace_tabs.h"
#include "main.h"
#include "frame_main.h"
#include "video_display.h"
#include "video_provider_manager.h"

#include <libaegisub/audio/provider.h>
#include <libaegisub/format_path.h>
#include <libaegisub/fs.h>
#include <libaegisub/keyframe.h>
#include <libaegisub/log.h>
#include <libaegisub/path.h>

#include <boost/algorithm/string/case_conv.hpp>
#include <cmath>
#include <wx/msgdlg.h>

Project::Project(agi::Context *c) : context(c) {
	BindConnection(OPT_SUB("Audio/Cache/Type", &Project::ReloadAudio, this));
	BindConnection(OPT_SUB("Audio/Provider", &Project::ReloadAudio, this));
	BindConnection(OPT_SUB("Provider/Audio/FFmpegSource/Decode Error Handling", &Project::ReloadAudio, this));
	BindConnection(OPT_SUB("Provider/Avisynth/Allow Ancient", &Project::ReloadVideo, this));
	BindConnection(OPT_SUB("Provider/Avisynth/Memory Max", &Project::ReloadVideo, this));
	BindConnection(OPT_SUB("Provider/Video/FFmpegSource/Decoding Threads", &Project::ReloadVideo, this));
	BindConnection(OPT_SUB("Provider/Video/FFmpegSource/Unsafe Seeking", &Project::ReloadVideo, this));
	BindConnection(OPT_SUB("Subtitle/Provider", &Project::ReloadVideo, this));
	BindConnection(OPT_SUB("Video/Provider", &Project::ReloadVideo, this));
}

Project::~Project() { }

void Project::UpdateRelativePaths() {
    if (host_lifetime==HostLifetime::Closing) return; // Provider teardown must not edit a sealed installation.
	using namespace std::string_view_literals;
	context->subtitleAccess->SetMetadata(SubtitleProjectAccess::MetadataField::AudioFile, context->path->MakeRelative(audio_file, "?script"sv).generic_string());
	context->subtitleAccess->SetMetadata(SubtitleProjectAccess::MetadataField::VideoFile, context->path->MakeRelative(video_file, "?script"sv).generic_string());
	context->subtitleAccess->SetMetadata(SubtitleProjectAccess::MetadataField::TimecodesFile, context->path->MakeRelative(timecodes_file, "?script"sv).generic_string());
	context->subtitleAccess->SetMetadata(SubtitleProjectAccess::MetadataField::KeyframesFile, context->path->MakeRelative(keyframes_file, "?script"sv).generic_string());
}

ProjectProperties Project::PropertiesForSave(agi::fs::path const& path) const {
    using namespace std::string_view_literals;
    auto properties = context->subtitleAccess->Read().Properties;
    agi::Path paths(*context->path);
    paths.SetToken("?script", path.parent_path());
    properties.audio_file = paths.MakeRelative(audio_file, "?script"sv).generic_string();
    properties.video_file = paths.MakeRelative(video_file, "?script"sv).generic_string();
    properties.timecodes_file = paths.MakeRelative(timecodes_file, "?script"sv).generic_string();
    properties.keyframes_file = paths.MakeRelative(keyframes_file, "?script"sv).generic_string();
    return properties;
}

void Project::ReloadAudio() {
	if (audio_provider)
		LoadAudio(audio_file);
}

void Project::ReloadVideo() {
	if (video_provider) {
		auto media = BeginMediaChange(_("Error loading file"));
	if (!media) return;
		DoLoadVideo(video_file);
		context->videoController->JumpToFrame(context->videoController->GetFrameN());
	}
}

void Project::ShowError(wxString const& message) {
	wxMessageBox(message, _("Error loading file"), wxOK | wxICON_ERROR | wxCENTER, context->parent);
}

void Project::ShowError(std::string const& message) {
	ShowError(to_wx(message));
}

bool Project::ReportRecoveryBlocked(wxString const& title) {
	if (context->subsController->InstallationStatus() != SubtitleModelInstallation::State::RecoveryBlocked)
		return false;
	wxMessageBox(_("The new subtitles were installed, but some parts of the interface could not switch to them.\n\nEditing, saving and opening files are disabled. Use File > Retry Subtitle Recovery to continue."),
		title, wxOK | wxICON_ERROR | wxCENTER, context->parent);
	return true;
}

std::optional<agi::SubtitleEditGate::ProjectWriteLease> Project::BeginMediaChange(wxString const& title) {
	if (context->subsController->IsInstalling() || context->subtitleEditGate.NeedsRebinding()) {
		if (!ReportRecoveryBlocked(title))
			LOG_W("project/media") << "Media change refused while the subtitle model is being installed";
		return std::nullopt;
	}
	// C1-C1c-13 (audit C4): e.g. a drop queued in a modal loop opened by a
	// selection or commit observer. Refused before any side effect.
	if (context->subtitleAccess->Read().IsNotifying()) {
		wxMessageBox(_("Files cannot be opened or closed while the editor is still updating. Try again."),
			title, wxOK | wxICON_ERROR | wxCENTER, context->parent);
		return std::nullopt;
	}
	auto registration = context->subtitleEditGate.TryBeginProjectWrite();
	if (!registration && context->workspaceTabs && context->workspaceTabs->Comparison())
		context->workspaceTabs->ShowComparison(); // the reason, in front
	if (!registration)
		wxMessageBox(_("The subtitles are being compared. Finish the comparison before opening or closing files."),
			title, wxOK | wxICON_ERROR | wxCENTER, context->parent);
	return registration;
}

agi::SubtitleEditGate::ProjectWriteLease Project::RequireMediaChange() const {
	if (context->subsController->IsInstalling() || context->subtitleEditGate.NeedsRebinding())
		throw std::logic_error("Media changes are blocked while the subtitle model is installing or awaiting recovery");
	if (context->subtitleAccess->Read().IsNotifying())
		throw std::logic_error("Media changes cannot start inside a subtitle observer notification");
	return context->subtitleAccess->BeginProjectWrite();
}

void Project::ReportPeripheralErrors(wxString const& heading) {
	auto const& errors = context->subsController->LastPeripheralErrors();
	if (errors.empty()) return;
	wxString message = heading;
	for (auto const& error : errors)
		message += "\n" + to_wx(error);
	wxMessageBox(message, _("Warning"), wxOK | wxICON_WARNING | wxCENTER, context->parent);
}

namespace {
wxString current_exception_message() {
	try { throw; }
	catch (agi::Exception const& e) { return to_wx(e.GetMessage()); }
	catch (std::exception const& e) { return to_wx(std::string(e.what())); }
	catch (...) { return _("Unknown error"); }
}
}

void Project::SetPath(agi::fs::path& var, const char *token, const char *mru, agi::fs::path const& value) {
	var = value;
	if (*token)
		context->path->SetToken(token, value);
	if (*mru)
		config::mru->Add(mru, value);
	UpdateRelativePaths();
}

bool Project::DoLoadSubtitles(agi::fs::path const& path, std::string encoding, ProjectProperties &properties, bool load_linked) {
	try {
		if (encoding.empty())
			encoding = CharSetDetect::GetEncoding(path);
	}
	catch (agi::UserCancelException const&) {
		return false;
	}
	catch (agi::fs::FileNotFound const&) {
		config::mru->Remove("Subtitle", path);
		ShowError(fmt_tl("%s not found.", path.string()));
		return false;
	}

	if (encoding != "binary") {
		// Try loading as timecodes and keyframes first since we can't
		// distinguish them based on filename alone, and just ignore failures
		// rather than trying to differentiate between malformed timecodes
		// files and things that aren't timecodes files at all
		try { DoLoadTimecodes(path); return false; } catch (...) { }
		try { DoLoadKeyframes(path); return false; } catch (...) { }
	}

	try {
		properties = context->subsController->Load(path, encoding.c_str());
	}
	catch (...) {
		// Published but unconfirmed: neither a successful load nor "unchanged".
		if (context->subsController->InstallationStatus() == SubtitleModelInstallation::State::RecoveryBlocked) {
			recovery_followup = load_linked ? RecoveryFollowup::LoadLinked : RecoveryFollowup::KeepMedia;
			ReportRecoveryBlocked(_("Error loading file"));
			return false;
		}
		// Every other failure happened before publication; the open document,
		// its history, metadata and path are unchanged.
		try { throw; }
		catch (agi::UserCancelException const&) { }
		catch (agi::fs::FileNotFound const&) {
			config::mru->Remove("Subtitle", path);
			ShowError(fmt_tl("%s not found.", path.string()));
		}
		catch (...) { ShowError(current_exception_message()); }
		return false;
	}

	// The document is Committed: the installation already set its selection and
	// active line from the stored active row, so it is not re-announced here.
	// Failed follow-up work is a warning, not a load failure.
	ReportPeripheralErrors(_("The subtitles were opened, but some follow-up steps failed:"));
	if (context->subsGrid)
		context->subsGrid->ScrollTo(properties.scroll_position);

	return true;
}

void Project::LoadSubtitles(agi::fs::path path, std::string encoding, bool load_linked) {
	if (!BeginMediaChange(_("Error loading file"))) return;
	ProjectProperties properties;
	if (!DoLoadSubtitles(path, encoding, properties, load_linked))
		return;

	if (load_linked)
		LoadUnloadFiles(properties);
	else
		UpdateRelativePaths();
}

void Project::SetSubtitlesFilename(agi::fs::path path) {
	auto media = RequireMediaChange();
	context->path->SetToken("?script", path.parent_path());
	UpdateRelativePaths();
}

bool Project::CloseSubtitles(bool return_home) {
	auto epoch = context->subtitleEditGate.Revision().document_epoch;
	try {
		context->subsController->Close();
	}
	catch (...) {
		if (context->subtitleEditGate.Revision().document_epoch != epoch)
			recovery_followup = return_home ? RecoveryFollowup::CloseToHome : RecoveryFollowup::LoadLinked;
		if (!ReportRecoveryBlocked(_("Error closing subtitles")))
			wxMessageBox(current_exception_message(), _("Error closing subtitles"), wxOK | wxICON_ERROR | wxCENTER, context->parent);
		return false;
	}
	// The installation already cleared ?script and selected the blank line.
	ReportPeripheralErrors(_("The subtitles were closed, but some follow-up steps failed:"));
	LoadUnloadFiles(context->subtitleAccess->Read().Properties);
	return true;
}

void Project::RetrySubtitleRecovery() {
	if (context->subsController->InstallationStatus() != SubtitleModelInstallation::State::RecoveryBlocked) return;
	if (context->frame) context->frame->ShowEditor();
	auto epoch = context->subtitleEditGate.Revision().document_epoch;
	auto action = recovery_followup;
	if (!context->subsController->RetryModelInstallation()) {
		ReportRecoveryBlocked(_("Subtitle Recovery"));
		return;
	}
	if (context->subtitleEditGate.Revision().document_epoch != epoch) return;
	recovery_followup = RecoveryFollowup::None;
	ReportPeripheralErrors(_("The subtitles were recovered, but some follow-up steps failed:"));
	if (action == RecoveryFollowup::LoadLinked || action == RecoveryFollowup::CloseToHome)
		LoadUnloadFiles(context->subtitleAccess->Read().Properties);
	else if (action == RecoveryFollowup::KeepMedia) UpdateRelativePaths();
	if (action == RecoveryFollowup::CloseToHome && context->frame) context->frame->ShowHome();
}

void Project::LoadUnloadFiles(ProjectProperties properties) {
	auto media = BeginMediaChange(_("Error loading file"));
	if (!media) return;
	auto load_linked = OPT_GET("App/Auto/Load Linked Files")->GetInt();
	if (!load_linked) return;

	auto audio     = context->path->MakeAbsolute(properties.audio_file, "?script");
	auto video     = context->path->MakeAbsolute(properties.video_file, "?script");
	auto timecodes = context->path->MakeAbsolute(properties.timecodes_file, "?script");
	auto keyframes = context->path->MakeAbsolute(properties.keyframes_file, "?script");
	// A subtitle in a project folder the workbench moved may name media as seen from the old place. The file
	// keeps what it says; a later save writes the path as seen from here.
	auto moved = [&](agi::fs::path& path, std::string const& stored) {
		if (path.empty() || context->path->IsDummyPath(path) || agi::fs::Exists(path)) return;
		auto found = WorkbenchMovedMedia(context->subsController->Filename(), stored);
		if (!found.empty()) path = found;
	};
	moved(audio, properties.audio_file);
	moved(video, properties.video_file);
	moved(timecodes, properties.timecodes_file);
	moved(keyframes, properties.keyframes_file);

	if (video == video_file && audio == audio_file && keyframes == keyframes_file && timecodes == timecodes_file)
		return;

	if (load_linked == 2) {
		// There are TOCTOU races here but they should not cause any actual harm.
		if (!agi::fs::Exists(audio) && !context->path->IsDummyPath(audio))
			audio = "";

		if (!agi::fs::Exists(video) && !context->path->IsDummyPath(video))
			video = "";

		if (!agi::fs::Exists(timecodes))
			timecodes = "";

		if (!agi::fs::Exists(keyframes))
			keyframes = "";

		if (video == video_file && audio == audio_file && keyframes == keyframes_file && timecodes == timecodes_file)
			return;

		wxString str = _("Do you want to load/unload the associated files?");
		str += "\n";

		auto append_file = [&](agi::fs::path const& p, wxString const& unload, wxString const& load) {
			if (p.empty())
				str += "\n" + unload;
			else
				str += "\n" + agi::wxformat(load, p);
		};

		if (audio != audio_file)
			append_file(audio, _("Unload audio"), _("Load audio file: %s"));
		if (video != video_file)
			append_file(video, _("Unload video"), _("Load video file: %s"));
		if (timecodes != timecodes_file)
			append_file(timecodes, _("Unload timecodes"), _("Load timecodes file: %s"));
		if (keyframes != keyframes_file)
			append_file(keyframes, _("Unload keyframes"), _("Load keyframes file: %s"));

		if (wxMessageBox(str, _("(Un)Load files?"), wxYES_NO | wxCENTRE, context->parent) != wxYES)
			return;
	}

	auto is_linked_avisynth = [](agi::fs::path const& linked, agi::fs::path const& current) {
		return linked != current && agi::fs::HasExtension(linked, "avs");
	};
	bool avisynth_audio = is_linked_avisynth(audio, audio_file);
	bool avisynth_video = is_linked_avisynth(video, video_file);
	if (avisynth_audio || avisynth_video) {
		wxString script_list;
		if (avisynth_audio) {
			script_list += "\n    ";
			script_list += audio.wstring();
		}
		if (avisynth_video && (!avisynth_audio || video != audio)) {
			script_list += "\n    ";
			script_list += video.wstring();
		}

		bool multiple_scripts = avisynth_audio && avisynth_video && audio != video;
		wxString message = multiple_scripts
			? _("The subtitle file references AviSynth scripts. AviSynth scripts can execute arbitrary code with your user permissions. Only load them if you trust the subtitle's author. You do not need to load these scripts to view or edit this subtitle file.\n\nScripts:")
			: _("The subtitle file references an AviSynth script. AviSynth scripts can execute arbitrary code with your user permissions. Only load it if you trust the subtitle's author. You do not need to load this script to view or edit this subtitle file.\n\nScript:");
		message += script_list;
		message += multiple_scripts
			? _("\n\nDo you want to load these scripts now?")
			: _("\n\nDo you want to load this script now?");

		wxMessageDialog dlg(
			context->parent, message, _("Load linked AviSynth script?"),
			wxYES_NO | wxNO_DEFAULT | wxICON_WARNING | wxCENTRE);
		dlg.SetYesNoLabels(_("Trust author && load"), _("Do not load"));
		if (dlg.ShowModal() != wxID_YES) {
			if (avisynth_audio)
				audio = audio_file;
			if (avisynth_video)
				video = video_file;
		}
	}

	bool loaded_video = false;
	if (video != video_file) {
		if (video.empty())
			CloseVideo();
		else if ((loaded_video = DoLoadVideo(video))) {
			auto vc = context->videoController.get();
			vc->JumpToFrame(properties.video_position);

			auto ar_mode = static_cast<AspectRatio>(properties.ar_mode);
			switch (ar_mode) {
				case AspectRatio::Default:
				case AspectRatio::Fullscreen:
				case AspectRatio::Widescreen:
				case AspectRatio::Cinematic:
					vc->SetAspectRatio(ar_mode);
					break;
				case AspectRatio::Custom:
					if (std::isfinite(properties.ar_value))
						vc->SetAspectRatio(properties.ar_value);
					else
						vc->SetAspectRatio(AspectRatio::Default);
					break;
				default:
					vc->SetAspectRatio(AspectRatio::Default);
					break;
			}
			context->videoDisplay->SetWindowZoom(properties.video_zoom);
		}
	}

	if (!timecodes.empty()) LoadTimecodes(timecodes);
	if (!keyframes.empty()) LoadKeyframes(keyframes);

	if (audio != audio_file) {
		if (audio.empty())
			CloseAudio();
		else
			DoLoadAudio(audio, false);
	}
	else if (loaded_video && OPT_GET("Video/Open Audio")->GetBool() && audio_file != video_file && video_provider->HasAudio())
		DoLoadAudio(video, true);
}

void Project::DoLoadAudio(agi::fs::path const& path, bool quiet) {
	auto media = RequireMediaChange();
	if (!progress)
		progress = new DialogProgress(context->parent);

	try {
		try {
			audio_provider = GetAudioProvider(path, *context->path, progress);
		}
		catch (agi::UserCancelException const&) { return; }
		catch (...) {
			config::mru->Remove("Audio", path);
			throw;
		}
	}
	catch (agi::fs::FileNotFound const& e) {
		return ShowError(_("The audio file was not found: ") + to_wx(e.GetMessage()));
	}
	catch (agi::AudioDataNotFound const& e) {
		if (quiet) {
			LOG_D("video/open/audio") << "File " << video_file << " has no audio data: " << e.GetMessage();
			return;
		}
		else
			return ShowError(_("None of the available audio providers recognised the selected file as containing audio data.\n\nThe following providers were tried:\n") + to_wx(e.GetMessage()));
	}
	catch (agi::AudioProviderError const& e) {
		return ShowError(_("None of the available audio providers have a codec available to handle the selected file.\n\nThe following providers were tried:\n") + to_wx(e.GetMessage()));
	}
	catch (agi::Exception const& e) {
		return ShowError(e.GetMessage());
	}

	SetPath(audio_file, "?audio", "Audio", path);
	AnnounceAudioProviderModified(audio_provider.get());
}

void Project::LoadAudio(agi::fs::path path) {
	auto media = BeginMediaChange(_("Error loading file"));
	if (!media) return;
	DoLoadAudio(path, false);
}

void Project::CloseAudio() {
	// Host destruction releases providers even for a recovery-blocked document.
	// UpdateRelativePaths already avoids all metadata writes in that state.
	auto media = host_lifetime == HostLifetime::Open ? BeginMediaChange(_("Error closing audio")) : std::nullopt;
	if (host_lifetime == HostLifetime::Open && !media) return;
	AnnounceAudioProviderModified(nullptr);
	audio_provider.reset();
	SetPath(audio_file, "?audio", "", "");
}

bool Project::DoLoadVideo(agi::fs::path const& path) {
	auto media = RequireMediaChange();
	if (!progress)
		progress = new DialogProgress(context->parent);

	try {
		video_provider = std::make_unique<AsyncVideoProvider>(path, context->subtitleAccess->Read().GetYCbCrMatrix(), context->videoController.get(), progress);
	}
	catch (agi::UserCancelException const&) { return false; }
	catch (agi::fs::FileSystemError const& err) {
		config::mru->Remove("Video", path);
		ShowError(to_wx(err.GetMessage()));
		return false;
	}
	catch (VideoProviderError const& err) {
		ShowError(to_wx(err.GetMessage()));
		return false;
	}

	AnnounceVideoProviderModified(video_provider.get());

	UpdateVideoProperties(context, video_provider.get());
	video_provider->LoadSubtitles(&context->subtitleAccess->Read());

	timecodes = video_provider->GetFPS();
	keyframes = video_provider->GetKeyFrames();

	timecodes_file.clear();
	keyframes_file.clear();
	SetPath(video_file, "?video", "Video", path);
	RecordWorkbenchFile(context, path, workbench::FileEvent::Opened);

	std::string warning = video_provider->GetWarning();
	if (!warning.empty())
		wxMessageBox(to_wx(warning), _("Warning"), wxICON_WARNING | wxOK);

	video_has_subtitles = false;
	if (agi::fs::HasExtension(path, "mkv"))
		video_has_subtitles = MatroskaWrapper::HasSubtitles(path);

	AnnounceKeyframesModified(keyframes);
	AnnounceTimecodesModified(timecodes);
	return true;
}

void Project::LoadVideo(agi::fs::path path) {
	if (path.empty()) return;
	auto media = BeginMediaChange(_("Error loading file"));
	if (!media) return;
	if (!DoLoadVideo(path)) return;
	if (OPT_GET("Video/Open Audio")->GetBool() && audio_file != video_file && video_provider->HasAudio())
		DoLoadAudio(video_file, true);

	double dar = video_provider->GetDAR();
	if (dar > 0)
		context->videoController->SetAspectRatio(dar);
	else
		context->videoController->SetAspectRatio(AspectRatio::Default);
	context->videoController->JumpToFrame(0);
}

void Project::CloseVideo() {
	auto media = host_lifetime == HostLifetime::Open ? BeginMediaChange(_("Error closing video")) : std::nullopt;
	if (host_lifetime == HostLifetime::Open && !media) return;
	AnnounceVideoProviderModified(nullptr);
	video_provider.reset();
	SetPath(video_file, "?video", "", "");
	video_has_subtitles = false;
	{ auto ui = context->subtitleAccess->UIState(); ui.ar_mode = 0; context->subtitleAccess->UpdateUIState(ui); }
	{ auto ui = context->subtitleAccess->UIState(); ui.ar_value = 0.0; context->subtitleAccess->UpdateUIState(ui); }
	{ auto ui = context->subtitleAccess->UIState(); ui.video_position = 0; context->subtitleAccess->UpdateUIState(ui); }
}

void Project::DoLoadTimecodes(agi::fs::path const& path) {
	auto media = RequireMediaChange();
	timecodes = agi::vfr::Framerate(path);
	SetPath(timecodes_file, "", "Timecodes", path);
	AnnounceTimecodesModified(timecodes);
}

void Project::LoadTimecodes(agi::fs::path path) {
	auto media = BeginMediaChange(_("Error loading file"));
	if (!media) return;
	try {
		DoLoadTimecodes(path);
	}
	catch (agi::fs::FileSystemError const& e) {
		ShowError(e.GetMessage());
		config::mru->Remove("Timecodes", path);
	}
	catch (agi::vfr::Error const& e) {
		ShowError(_("Failed to parse timecodes file: ") + to_wx(e.GetMessage()));
		config::mru->Remove("Timecodes", path);
	}
}

void Project::CloseTimecodes() {
	auto media = BeginMediaChange(_("Error closing timecodes"));
	if (!media) return;
	timecodes = video_provider ? video_provider->GetFPS() : agi::vfr::Framerate{};
	SetPath(timecodes_file, "", "", "");
	AnnounceTimecodesModified(timecodes);
}

void Project::DoLoadKeyframes(agi::fs::path const& path) {
	auto media = RequireMediaChange();
	keyframes = agi::keyframe::Load(path);
	SetPath(keyframes_file, "", "Keyframes", path);
	AnnounceKeyframesModified(keyframes);
}

bool Project::LoadKeyframes(agi::fs::path path) {
	auto media = BeginMediaChange(_("Error loading file"));
	if (!media) return false;
	try {
		DoLoadKeyframes(path);
		return true;
	}
	catch (agi::fs::FileSystemError const& e) {
		ShowError(e.GetMessage());
		config::mru->Remove("Keyframes", path);
	}
	catch (agi::keyframe::KeyframeFormatParseError const& e) {
		ShowError(_("Failed to parse keyframes file: ") + to_wx(e.GetMessage()));
		config::mru->Remove("Keyframes", path);
	}
	catch (agi::keyframe::UnknownKeyframeFormatError const& e) {
		ShowError(_("Keyframes file in unknown format: ") + to_wx(e.GetMessage()));
		config::mru->Remove("Keyframes", path);
	}
	return false;
}

void Project::CloseKeyframes() {
	auto media = BeginMediaChange(_("Error closing keyframes"));
	if (!media) return;
	keyframes = video_provider ? video_provider->GetKeyFrames() : std::vector<int>{};
	SetPath(keyframes_file, "", "", "");
	AnnounceKeyframesModified(keyframes);
}

void Project::LoadList(std::vector<agi::fs::path> const& files, bool from_drop) {
	// Check only: the list may contain subtitles, whose installation needs an
	// exclusive borrow that a held registration would refuse. Each media step
	// below takes its own registration.
	// Keep these lists sorted

	// Subtitle formats
	const char *subsList[] = {
		".ass",
		".srt",
		".ssa",
		".sub",
		".ttxt"
	};
	auto is_subtitle = [&](std::string const& ext) {
		return std::binary_search(std::begin(subsList), std::end(subsList), ext.c_str(),
			[](const char *a, const char *b) { return strcmp(a, b) < 0; });
	};

	auto video_formats = VideoProviderFactory::GetFileExtensions();
	auto audio_formats = GetAudioProviderFileExtensions();
	auto search = [](auto const& formats, std::string const& str) {
		return std::binary_search(formats.begin(), formats.end(), str);
	};

	agi::fs::path audio, video, subs, timecodes, keyframes;
	for (auto file : files) {
		if (file.is_relative()) file = agi::fs::Absolute(file);
		auto ext = file.extension().string();
		boost::to_lower(ext);
		if (!agi::fs::FileExists(file)) {
			if (is_subtitle(ext)) {
				ShowError(fmt_tl("%s not found.", file.string()));
				return;
			}
			continue;
		}

		// Classify without installing media before the subtitle decision.
		if (ext == ".txt" || ext == ".log") {
			try {
				agi::vfr::Framerate probe(file);
				if (timecodes.empty()) timecodes = file;
				continue;
			} catch (...) { }
			try {
				agi::keyframe::Load(file);
				if (keyframes.empty()) keyframes = file;
				continue;
			} catch (...) { }

			if (subs.empty() && ext != ".log")
				subs = file;
			continue;
		}

		if (subs.empty() && is_subtitle(ext))
			subs = file;
		if (video.empty() && search(video_formats, ext))
			video = file;
		if (audio.empty() && search(audio_formats, ext))
			audio = file;
	}

	if (from_drop && !subs.empty() && (context->subsController->HasFile() || context->subsController->IsModified())) {
		if (!BeginMediaChange(_("Error loading file"))) return;
		wxMessageDialog prompt(context->parent,
			fmt_tl("Compare %s with the subtitles currently open?\nComparison keeps the current document open. Choose Open Normally to replace it.", subs.filename()),
			_("Compare Dropped Subtitles"), wxYES_NO | wxCANCEL | wxYES_DEFAULT | wxICON_QUESTION);
		prompt.SetYesNoLabels(_("Compare"), _("Open Normally"));
		auto choice = prompt.ShowModal();
		if (choice == wxID_YES) {
			context->videoController->Stop();
			OpenCompareTab(context, subs);
			return;
		}
		if (choice != wxID_NO) return;
	}
	ProjectProperties properties;
	bool opened_subtitles = false;
	if (!subs.empty() && context->frame) {
		if (auto owner = wxGetApp().ActivateOpenSubtitle(subs)) {
			if (owner != context) {
				owner->project->LoadList(files);
				return;
			}
			subs.clear();
		}
	}
	if (!BeginMediaChange(_("Error loading file"))) return;
	if (subs.empty() && video.empty() && audio.empty() && timecodes.empty() && keyframes.empty()) return;
	if (!subs.empty()) {
		if (context->subsController->TryToClose() == wxCANCEL || !DoLoadSubtitles(subs, "", properties, false)) return;
		opened_subtitles = true;
	}

	if (!video.empty() && DoLoadVideo(video)) {
		double dar = video_provider->GetDAR();
		if (dar > 0)
			context->videoController->SetAspectRatio(dar);
		else
			context->videoController->SetAspectRatio(AspectRatio::Default);
		context->videoController->JumpToFrame(0);
	}
	if (!timecodes.empty()) LoadTimecodes(timecodes);
	if (!keyframes.empty()) LoadKeyframes(keyframes);

	if (!audio.empty())
		DoLoadAudio(audio, false);
	else if (OPT_GET("Video/Open Audio")->GetBool() && audio_file != video_file)
		DoLoadAudio(video_file, true);

	if (opened_subtitles)
		LoadUnloadFiles(properties);
}
