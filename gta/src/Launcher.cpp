// Minecraft starts with GTA (SkyCraft's Launcher.cpp).
#include "Launcher.h"

#include <ole2.h>
#include <ExDisp.h>
#include <ShlDisp.h>
#include <ShlObj.h>
#include <TlHelp32.h>
#include <servprov.h>
#include <wrl/client.h>

#include <filesystem>
#include <fstream>
#include <thread>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "shell32.lib")

namespace gtacraft::Launcher
{
	namespace
	{
		std::atomic<Status> status{ Status::kOff };

		std::wstring Widen(const std::string& a_text)
		{
			if (a_text.empty()) {
				return {};
			}
			const int    n = ::MultiByteToWideChar(CP_ACP, 0, a_text.data(), static_cast<int>(a_text.size()), nullptr, 0);
			std::wstring out(static_cast<std::size_t>(n), L'\0');
			::MultiByteToWideChar(CP_ACP, 0, a_text.data(), static_cast<int>(a_text.size()), out.data(), n);
			return out;
		}

		std::wstring ExpandEnv(const std::wstring& a_path)
		{
			wchar_t     buf[MAX_PATH * 2];
			const DWORD n = ::ExpandEnvironmentStringsW(a_path.c_str(), buf, static_cast<DWORD>(std::size(buf)));
			return n > 0 && n <= std::size(buf) ? std::wstring(buf) : a_path;
		}

		std::string IniString(const char* a_key, const char* a_default)
		{
			char value[1024]{};
			::GetPrivateProfileStringA("Minecraft", a_key, a_default, value, sizeof(value), (ModuleDir() + "\\GtaCraft.ini").c_str());
			return value;
		}

		// Runs a program the way double-clicking it would: started by the desktop's Explorer, not by
		// GTA, so Minecraft isn't GTA's child (nor in a mod manager's virtual files).
		bool OpenFromDesktop(const std::wstring& a_file, const std::wstring& a_args, const std::wstring& a_dir, int a_show)
		{
			using Microsoft::WRL::ComPtr;
			ComPtr<IShellWindows> windows;
			if (FAILED(::CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows)))) {
				return false;
			}
			VARIANT location{};
			location.vt = VT_I4;
			location.lVal = CSIDL_DESKTOP;
			VARIANT           empty{};
			long              hwnd = 0;
			ComPtr<IDispatch> desktop;
			if (FAILED(windows->FindWindowSW(&location, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &desktop)) || !desktop) {
				return false;
			}
			ComPtr<IServiceProvider>     services;
			ComPtr<IShellBrowser>        browser;
			ComPtr<IShellView>           view;
			ComPtr<IDispatch>            background;
			ComPtr<IShellFolderViewDual> folderView;
			ComPtr<IDispatch>            application;
			ComPtr<IShellDispatch2>      shell;
			if (FAILED(desktop.As(&services)) || FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
				FAILED(browser->QueryActiveShellView(&view)) || FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background))) ||
				FAILED(background.As(&folderView)) || FAILED(folderView->get_Application(&application)) || FAILED(application.As(&shell))) {
				return false;
			}
			BSTR    file = ::SysAllocString(a_file.c_str());
			VARIANT args{}, dir{}, operation{}, show{};
			args.vt = dir.vt = operation.vt = VT_BSTR;
			args.bstrVal = ::SysAllocString(a_args.c_str());
			dir.bstrVal = ::SysAllocString(a_dir.c_str());
			operation.bstrVal = ::SysAllocString(L"open");
			show.vt = VT_I4;
			show.lVal = a_show;
			const HRESULT hr = shell->ShellExecute(file, args, dir, operation, show);
			::SysFreeString(file);
			::VariantClear(&args);
			::VariantClear(&dir);
			::VariantClear(&operation);
			return SUCCEEDED(hr);
		}

		std::filesystem::path FindPrism()
		{
			for (const wchar_t* candidate : { L"%LOCALAPPDATA%\\GTASaCraft\\Prism\\prismlauncher.exe", L"%LOCALAPPDATA%\\Programs\\PrismLauncher\\prismlauncher.exe",
					 L"%ProgramFiles%\\PrismLauncher\\prismlauncher.exe" }) {
				std::filesystem::path p = ExpandEnv(candidate);
				if (std::filesystem::exists(p)) {
					return p;
				}
			}
			return {};
		}

		// The Minecraft GTASaCraft ships (tools/package.ps1): portable Prism Launcher with a ready
		// "GTASaCraft" instance, shared with the Skyrim plugin's.
		std::filesystem::path Bundle() { return std::filesystem::path(ModuleDir()) / "GtaCraft" / "GTASaCraft-Minecraft.zip"; }

		std::filesystem::path InstallDir() { return ExpandEnv(L"%LOCALAPPDATA%\\GTASaCraft"); }

		// Unpacks the bundle to %LOCALAPPDATA%\GTASaCraft the first time, and again whenever this one
		// differs from the one unpacked. Prism's own data there (the signed-in account, downloaded
		// Minecraft and Java, the GTASaCraft world) is kept; the instance's GTASaCraft, Fabric API and e4mc
		// jars are replaced, so both halves always match.
		std::filesystem::path EnsureBundle()
		{
			const auto      bundle = Bundle();
			const auto      dir = InstallDir();
			const auto      prism = dir / "Prism" / "prismlauncher.exe";
			std::error_code ec;
			const auto      stamp = std::to_string(std::filesystem::file_size(bundle, ec)) + " " +
			                   std::to_string(std::filesystem::last_write_time(bundle, ec).time_since_epoch().count());
			std::string installed;
			if (std::ifstream in{ dir / "bundle.stamp" }; in) {
				std::getline(in, installed);
			}
			if (installed == stamp && std::filesystem::exists(prism)) {
				return prism;
			}
			Log("Minecraft: unpacking GTASaCraft's Minecraft to %s", dir.string().c_str());
			std::filesystem::create_directories(dir, ec);
			for (const auto& entry : std::filesystem::directory_iterator(dir / "Prism" / "instances" / "GTASaCraft" / ".minecraft" / "mods", ec)) {
				const auto name = entry.path().filename().string();
				if (name.starts_with("gtasacraft-") || name.starts_with("fabric-api-") || name.starts_with("e4mc-")) {
					std::filesystem::remove(entry.path(), ec);
				}
			}
			std::wstring        command = L"\"" + ExpandEnv(L"%SystemRoot%\\System32\\tar.exe") + L"\" -xf \"" + bundle.wstring() + L"\" -C \"" + dir.wstring() + L"\"";
			STARTUPINFOW        si{ sizeof(si) };
			PROCESS_INFORMATION pi{};
			DWORD               code = 1;
			if (::CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
				::WaitForSingleObject(pi.hProcess, 5 * 60 * 1000);
				::GetExitCodeProcess(pi.hProcess, &code);
				::CloseHandle(pi.hThread);
				::CloseHandle(pi.hProcess);
			}
			if (code != 0 || !std::filesystem::exists(prism)) {
				Log("Minecraft: unpacking failed (tar exit code %lu)", code);
				return {};
			}
			// Prism's settings: only the first time (after that they're the player's).
			const auto cfg = dir / "Prism" / "prismlauncher.cfg";
			if (!std::filesystem::exists(cfg)) {
				std::filesystem::copy_file(dir / "defaults" / "prismlauncher.cfg", cfg, ec);
			}
			std::ofstream(dir / "bundle.stamp") << stamp;
			return prism;
		}

		// Runs a program the way double-clicking it would (OpenFromDesktop), or directly if there's
		// no desktop shell to ask. Batch files go through cmd, without a console window.
		bool Start(const std::filesystem::path& a_program, const std::wstring& a_args)
		{
			const auto         ext = a_program.extension().wstring();
			const bool         script = _wcsicmp(ext.c_str(), L".bat") == 0 || _wcsicmp(ext.c_str(), L".cmd") == 0;
			const std::wstring dir = a_program.parent_path().wstring();
			const HRESULT      com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			const bool         viaDesktop = OpenFromDesktop(a_program.wstring(), a_args, dir, script ? SW_HIDE : SW_SHOWNORMAL);
			if (SUCCEEDED(com)) {
				::CoUninitialize();
			}
			if (viaDesktop) {
				Log("Minecraft: started %s", a_program.string().c_str());
				return true;
			}
			std::wstring command = script ? L"cmd.exe /c \"\"" + a_program.wstring() + L"\" " + a_args + L"\"" : L"\"" + a_program.wstring() + L"\" " + a_args;
			STARTUPINFOW        si{ sizeof(si) };
			PROCESS_INFORMATION pi{};
			if (!::CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, script ? CREATE_NO_WINDOW : 0, nullptr, dir.c_str(), &si, &pi)) {
				Log("Minecraft: couldn't start %s (error %lu)", a_program.string().c_str(), ::GetLastError());
				return false;
			}
			::CloseHandle(pi.hThread);
			::CloseHandle(pi.hProcess);
			Log("Minecraft: started %s (directly)", a_program.string().c_str());
			return true;
		}
	}

	Status GetStatus() { return status.load(); }

	// A Minecraft with the GTASaCraft mod holds this mutex while it runs (SkyLink.announceRunning).
	bool MinecraftRunning()
	{
		HANDLE mutex = ::OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\GTASaCraft_v1_minecraft");
		if (mutex) {
			::CloseHandle(mutex);
			return true;
		}
		return false;
	}

	bool PrismRunning()
	{
		HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (snapshot == INVALID_HANDLE_VALUE) {
			return false;
		}
		PROCESSENTRY32W entry{ sizeof(entry) };
		bool            found = false;
		for (BOOL more = ::Process32FirstW(snapshot, &entry); more && !found; more = ::Process32NextW(snapshot, &entry)) {
			found = _wcsicmp(entry.szExeFile, L"prismlauncher.exe") == 0;
		}
		::CloseHandle(snapshot);
		return found;
	}

	void StartMinecraft()
	{
		if (IniInt("Minecraft", "bStartWithGta", 1) == 0) {
			Log("Minecraft: not started with GTA (bStartWithGta = 0)");
			return;
		}
		if (MinecraftRunning()) {
			Log("Minecraft: already running");
			status = Status::kRunning;
			// It may be the last GTA's Minecraft on its way out (it quits a few seconds after that GTA
			// closes): if it goes within the minute, start one for this GTA.
			std::thread([] {
				for (int i = 0; i < 60; ++i) {
					::Sleep(1000);
					if (!MinecraftRunning()) {
						Log("Minecraft: the one that was running has quit; starting another");
						::Sleep(3000);  // let its launcher close too
						StartMinecraft();
						return;
					}
				}
			}).detach();
			return;
		}
		std::filesystem::path chosen = ExpandEnv(Widen(IniString("sLauncher", "")));
		if (!chosen.empty() && chosen.is_relative()) {
			chosen = std::filesystem::path(ModuleDir()) / chosen;  // relative to the GTA folder
		}
		const std::string           argsText = IniString("sArguments", "--launch GTASaCraft");
		const std::wstring          args = Widen(argsText);
		const bool                  bundled = chosen.empty() && std::filesystem::exists(Bundle());
		const std::filesystem::path installed = chosen.empty() && !bundled ? FindPrism() : std::filesystem::path{};
		if (chosen.empty() && !bundled && installed.empty()) {
			Log("Minecraft: not started: no GtaCraft\\GTASaCraft-Minecraft.zip next to the ASI and no Prism Launcher installed; set sLauncher in GtaCraft.ini");
			status = Status::kNoLauncher;
			return;
		}
		if (!chosen.empty() && !std::filesystem::exists(chosen)) {
			Log("Minecraft: not started: %s doesn't exist (sLauncher in GtaCraft.ini)", chosen.string().c_str());
			status = Status::kNoLauncher;
			return;
		}
		status = Status::kStarting;
		// Off the main thread: unpacking and talking to Explorer take a moment.
		std::thread([chosen, installed, bundled, args, argsText] {
			std::filesystem::path program = !chosen.empty() ? chosen : installed;
			if (bundled) {
				program = EnsureBundle();
				if (program.empty()) {
					status = Status::kFailed;
					return;
				}
				if (!std::filesystem::exists(program.parent_path() / "accounts.json")) {
					status = Status::kSignIn;  // first time: Prism asks for the Microsoft account
				}
			}
			Log("Minecraft: starting %s %s", program.string().c_str(), argsText.c_str());
			if (!Start(program, args)) {
				status = Status::kFailed;
			}
		}).detach();
	}
}
