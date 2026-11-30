// SPDX-License-Identifier: ISC
#include "workbench_keychain.h"
#include "secret.h"

#ifdef _WIN32
#include <libaegisub/sha256.h>

#include <filesystem>
#include <fstream>
#include <iterator>

#include <windows.h>
#include <dpapi.h>
#include <knownfolders.h>
#include <shlobj.h>
#endif

namespace {
#ifdef _WIN32
constexpr size_t credential_limit = 2400; // under CRED_MAX_CREDENTIAL_BLOB_SIZE, 2560 bytes
constexpr char file_pointer[] = "dpapi-file:";

// Whether the library is in this user's Local AppData, which only the user can read.
bool PrivateFolder(workbench::Path const& folder) {
	PWSTR local = nullptr;
	if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return false;
	std::filesystem::path base(local);
	CoTaskMemFree(local);
	std::error_code ec;
	auto inside = std::filesystem::weakly_canonical(folder, ec).lexically_relative(std::filesystem::weakly_canonical(base, ec));
	return !ec && !inside.empty() && *inside.begin() != "..";
}

std::filesystem::path FileFor(workbench::Path const& folder, std::string const& key) {
	agi::Sha256 hash;
	hash.Update(key);
	return std::filesystem::path(folder) / (hash.HexDigest() + ".bin");
}

bool Protect(std::string const& value, std::string& out) {
	DATA_BLOB in{static_cast<DWORD>(value.size()), reinterpret_cast<BYTE*>(const_cast<char*>(value.data()))}, blob{};
	// Without CRYPTPROTECT_LOCAL_MACHINE: only this user on this machine can decrypt it.
	if (!CryptProtectData(&in, L"Aegisub workbench credential", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &blob)) return false;
	out.assign(reinterpret_cast<char*>(blob.pbData), blob.cbData);
	SecureZeroMemory(blob.pbData, blob.cbData);
	LocalFree(blob.pbData);
	return true;
}

std::optional<std::string> Unprotect(std::string const& data) {
	DATA_BLOB in{static_cast<DWORD>(data.size()), reinterpret_cast<BYTE*>(const_cast<char*>(data.data()))}, blob{};
	if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &blob)) return std::nullopt;
	std::string value(reinterpret_cast<char*>(blob.pbData), blob.cbData);
	SecureZeroMemory(blob.pbData, blob.cbData);
	LocalFree(blob.pbData);
	return value;
}

bool WriteFileReplacing(std::filesystem::path const& file, std::string const& data) {
	auto temporary = file;
	temporary += L".tmp";
	{
		std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
		if (!out.write(data.data(), static_cast<std::streamsize>(data.size())) || !out.flush()) return false;
	}
	if (MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
	std::error_code ec;
	std::filesystem::remove(temporary, ec);
	return false;
}
#endif
}

workbench::SecretKeeper WorkbenchKeeper(workbench::Path const& database) {
	workbench::SecretKeeper keeper;
#ifdef _WIN32
	auto folder = workbench::Path(database.parent_path() / "credentials");
	keeper.save = [folder](std::string const& key, std::string const& value) {
		if (value.size() <= credential_limit) return secret::Save(key, value);
		if (!PrivateFolder(folder)) return false;
		std::error_code ec;
		std::filesystem::create_directories(folder, ec);
		std::string blob;
		auto file = FileFor(folder, key);
		if (ec || !Protect(value, blob) || !WriteFileReplacing(file, blob)) return false;
		if (secret::Save(key, file_pointer + file.filename().string())) return true;
		std::filesystem::remove(file, ec);
		return false;
	};
	keeper.load = [folder](std::string const& key) -> std::optional<std::string> {
		auto value = secret::Load(key);
		if (!value || !value->starts_with(file_pointer)) return value;
		auto file = FileFor(folder, key);
		if (value->substr(sizeof file_pointer - 1) != file.filename().string()) return std::nullopt;
		std::ifstream in(file, std::ios::binary);
		if (!in) return std::nullopt;
		std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		return Unprotect(data);
	};
	keeper.forget = [folder](std::string const& key) {
		std::error_code ec;
		auto file = FileFor(folder, key);
		std::filesystem::remove(file, ec);
		bool removed = secret::Forget(key);
		return !ec && !std::filesystem::exists(file, ec) && removed;
	};
#else
	(void)database;
	keeper.save = [](std::string const& key, std::string const& value) { return secret::Save(key, value); };
	keeper.load = [](std::string const& key) { return secret::Load(key); };
	keeper.forget = [](std::string const& key) { return secret::Forget(key); };
#endif
	return keeper;
}
