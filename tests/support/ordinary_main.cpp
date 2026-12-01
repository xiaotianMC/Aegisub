// Copyright (c) 2026, Aegisub contributors
// SPDX-License-Identifier: ISC
#include <gtest/gtest.h>
#include "options.h"
#include "libresrc/libresrc.h"
#include "subtitles_provider_libass.h"
#include "command/command.h"
#include "include/aegisub/hotkey.h"
#include <libaegisub/dispatch.h>
#include <libaegisub/log.h>
#include <libaegisub/path.h>
#include <libaegisub/mru.h>
#include <libaegisub/util.h>
#include <wx/app.h>
#include <wx/evtloop.h>
#include <wx/image.h>
#include <wx/log.h>
#include <cstdio>
#include <filesystem>

int main(int argc, char** argv) {
    // Reuse AegisubApp's factory, but never run OnInit (which opens the editor,
    // loads user settings, scripts and recovery files).
    if (!wxEntryStart(argc, argv)) return 2;
    wxInitAllImageHandlers();
    wxLog::SetActiveTarget(new wxLogStderr);
    wxSetAssertHandler([](wxString const& file, int line, wxString const& func, wxString const& condition, wxString const& message) {
        std::fprintf(stderr, "wx assertion %s:%d in %s: %s%s%s\n", file.utf8_str().data(), line, func.utf8_str().data(),
            condition.utf8_str().data(), message.empty() ? "" : " - ", message.utf8_str().data());
        std::abort();
    });
    agi::dispatch::Init([](agi::dispatch::Thunk work) { wxTheApp->CallAfter(std::move(work)); });
    agi::util::InitLocale();
    agi::log::LogSink log; agi::log::log = &log;
    agi::Path paths;
    auto native_root = std::filesystem::current_path() / "ordinary-user";
    std::filesystem::create_directories(native_root);
    auto root = agi::fs::path(native_root.wstring());
    paths.SetToken("?user", root); paths.SetToken("?local", root); paths.SetToken("?state", root); paths.SetToken("?cache", root); paths.SetToken("?data", root);
    config::path = &paths;
    agi::Options options{"", GET_DEFAULT_CONFIG(default_config), agi::Options::FLUSH_SKIP};
    config::opt = &options;
    options.Get("App/Auto/Save")->SetBool(false);
    options.Get("App/Auto/Save on Every Change")->SetBool(false);
    agi::MRUManager mru{root / "mru.json", GET_DEFAULT_CONFIG(default_mru), &options};
    config::mru = &mru;
    // The real style editor constructs a preview, so initialize its production
    // font worker just as AegisubApp::OnInit does.
    libass::CacheFonts();
    hotkey::init(); cmd::init_builtin_commands();
    ::testing::InitGoogleTest(&argc, argv);
    // An active loop for the tests' yields to dispatch through, as the editor has one: without it wxMSW's Yield
    // dispatches no window message, so timers never fire there.
    int result;
    {
        wxGUIEventLoop loop;
        wxEventLoopActivator active(&loop);
        result = RUN_ALL_TESTS();
    }
    cmd::clear();
    config::mru = nullptr; config::opt = nullptr; config::path = nullptr;
    wxEntryCleanup();
    libass::StopLogging(); // C1-C1c-14 (audit C9): before the log sink goes away
    agi::log::log = nullptr;
    return result;
}
