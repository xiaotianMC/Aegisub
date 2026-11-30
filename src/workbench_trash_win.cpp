// SPDX-License-Identifier: ISC
#include "workbench_trash.h"
#include "compat.h"
#include "workbench_internal.h"

#include <windows.h>
#include <sddl.h>
#include <shlobj.h>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>
#include <wx/intl.h>
#include <wx/log.h>
#include <stdexcept>

namespace {
void RequireSuccess(HRESULT result) {
	if (result == S_OK) return;
	auto code = static_cast<unsigned long>(result);
	auto message = _("The system could not move the folder to Trash.") + wxString::Format(" (0x%08lx)", code);
	auto reason = wxSysErrorMsgStr(code).Trim();
	if (!reason.empty()) message += "\n" + reason;
	throw std::runtime_error(from_wx(message));
}

struct Apartment {
	Apartment() {
		auto result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		if (result != S_FALSE) RequireSuccess(result);
	}
	~Apartment() { CoUninitialize(); }
};

struct ReleaseInterface {
	void operator()(IUnknown* object) const { object->Release(); }
};

template<class Interface> using ComPtr = std::unique_ptr<Interface, ReleaseInterface>;
}

void workbench::TrashFolder(Path const& folder) {
	Apartment apartment;
	IShellItem* raw_item = nullptr;
	auto result = SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&raw_item));
	ComPtr<IShellItem> item(raw_item);
	RequireSuccess(result);

	IShellItem* raw_parent = nullptr;
	result = item->GetParent(&raw_parent);
	ComPtr<IShellItem> parent(raw_parent);
	RequireSuccess(result);

	ITransferSource* raw_source = nullptr;
	result = parent->BindToHandler(nullptr, BHID_Transfer, IID_PPV_ARGS(&raw_source));
	ComPtr<ITransferSource> source(raw_source);
	RequireSuccess(result);

	IShellItem* raw_trash = nullptr;
	result = SHGetKnownFolderItem(FOLDERID_RecycleBinFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&raw_trash));
	ComPtr<IShellItem> trash(raw_trash);
	RequireSuccess(result);

	// Request recycling directly. A general shell delete can choose permanent deletion.
	IShellItem* raw_recycled = nullptr;
	result = source->RecycleItem(item.get(), trash.get(), TSF_NORMAL, &raw_recycled);
	ComPtr<IShellItem> recycled(raw_recycled);
	if (FAILED(result) || !recycled) RequireSuccess(result == S_OK ? E_UNEXPECTED : result);
}

namespace {
// The string form of the current user's SID, which names the user's folder in each volume's recycle bin.
std::wstring UserSid() {
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
	DWORD size = 0;
	GetTokenInformation(token, TokenUser, nullptr, 0, &size);
	std::vector<unsigned char> buffer(size);
	std::wstring result;
	if (size && GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
		LPWSTR text = nullptr;
		if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &text)) {
			result = text;
			LocalFree(text);
		}
	}
	CloseHandle(token);
	return result;
}

// The original path that a $I record names, or empty when its format is unknown.
std::wstring RecordedPath(workbench::Path const& info) {
	std::ifstream in(info, std::ios::binary);
	std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (bytes.size() < 24) return {};
	int64_t version;
	std::memcpy(&version, bytes.data(), sizeof version);
	size_t offset = 24, length = 260;
	if (version == 2) {
		if (bytes.size() < 28) return {};
		uint32_t count;
		std::memcpy(&count, bytes.data() + 24, sizeof count);
		offset = 28; length = count;
	}
	else if (version != 1) return {};
	if (bytes.size() < offset + length * 2) length = (bytes.size() - offset) / 2;
	std::wstring path(length, L'\0');
	std::memcpy(path.data(), bytes.data() + offset, length * 2);
	path.resize(wcsnlen(path.c_str(), path.size()));
	return path;
}
}

std::optional<workbench::TrashedEntry> workbench::FindTrashed(Path const& original, std::string const& identity) {
	namespace fs = std::filesystem;
	auto sid = UserSid();
	if (identity.empty() || sid.empty() || !original.has_root_name()) return std::nullopt;
	auto bin = original.root_name() / L"\\$Recycle.Bin" / sid;
	std::error_code error;
	for (fs::directory_iterator it(bin, error), end; !error && it != end; it.increment(error)) {
		Path item(it->path());
		auto name = item.filename().wstring();
		if (!name.starts_with(L"$R")) continue;
		try { if (detail::Linked(item) || detail::EntryIdentity(item) != identity) continue; }
		catch (std::exception const&) { continue; }
		auto info = bin / (L"$I" + name.substr(2));
		auto recorded = RecordedPath(info);
		if (!recorded.empty() && CompareStringOrdinal(recorded.c_str(), -1, original.c_str(), -1, TRUE) != CSTR_EQUAL) continue;
		return TrashedEntry{item, detail::PathOccupied(info) ? info : Path()};
	}
	return std::nullopt;
}
