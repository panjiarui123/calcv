// downloader.cpp
#include <windows.h>
#include <urlmon.h>
#include <fstream>
#include <stdexcept>
#include <string>
#include "updater.h"
#include <sys/stat.h>

extern "C" int stat64i32(const char* path, struct _stat64i32* buffer) {
	return _stat64i32(path, buffer);
}

// 标准的 COM 进度回调类（替代原本报错的 DownloadProgressCallback 函数）
class DownloadCallback : public IBindStatusCallback {
public:
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
		if (riid == IID_IUnknown || riid == IID_IBindStatusCallback) {
			*ppv = this;
			return S_OK;
		}
		*ppv = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override {
		return 1;
	}
	ULONG STDMETHODCALLTYPE Release() override {
		return 1;
	}

	HRESULT STDMETHODCALLTYPE OnProgress(ULONG ulProgress, ULONG ulProgressMax, ULONG, LPCWSTR) override {
		g_downloadProgress = ulProgress;
		g_downloadTotal = ulProgressMax;
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnStartBinding(DWORD, IBinding*) override {
		return E_NOTIMPL;
	}
	HRESULT STDMETHODCALLTYPE GetPriority(LONG*) override {
		return E_NOTIMPL;
	}
	HRESULT STDMETHODCALLTYPE OnLowResource(DWORD) override {
		return E_NOTIMPL;
	}
	HRESULT STDMETHODCALLTYPE OnStopBinding(HRESULT, LPCWSTR) override {
		return E_NOTIMPL;
	}
	HRESULT STDMETHODCALLTYPE GetBindInfo(DWORD*, BINDINFO*) override {
		return E_NOTIMPL;
	}
	HRESULT STDMETHODCALLTYPE OnDataAvailable(DWORD, DWORD, FORMATETC*, STGMEDIUM*) override {
		return E_NOTIMPL;
	}
	HRESULT STDMETHODCALLTYPE OnObjectAvailable(REFIID, IUnknown*) override {
		return E_NOTIMPL;
	}
};

void DoRealUpdate() {
	try {
		const std::string sha_url  = "https://panjiarui123.github.io/download/calcv_sha256.txt";
		const std::string exe_url  = "https://panjiarui123.github.io/download/setup.exe";
		const std::string sha_path = "calcv_sha256.txt";
		const std::string exe_path = "setup_new.exe";

		g_downloadFinished = false;
		g_downloadFailed = false;
		g_downloadProgress = 0;
		g_downloadTotal = 0;

		HRESULT hr = URLDownloadToFileA(nullptr, sha_url.c_str(), sha_path.c_str(), 0, nullptr);
		if (hr != S_OK) throw std::runtime_error("SHA256 文件下载失败");

		DownloadCallback progressCb;
		hr = URLDownloadToFileA(nullptr, exe_url.c_str(), exe_path.c_str(), 0, &progressCb);
		if (hr != S_OK) throw std::runtime_error("安装包下载失败");

		std::ifstream sha_in(sha_path);
		if (!sha_in.is_open()) throw std::runtime_error("无法读取 SHA256 文件");
		std::string sha_expected;
		std::getline(sha_in, sha_expected);
		sha_in.close();

		// 顺手去除 sha_expected 末尾可能存在的 \r 回车符（防止 GitHub 文本换行符差异导致校验失败）
		while (!sha_expected.empty() && (sha_expected.back() == '\r' || sha_expected.back() == '\n' || sha_expected.back() == ' ')) {
			sha_expected.pop_back();
		}

		if (!verify_sha256(exe_path, sha_expected))
			throw std::runtime_error("SHA256 校验失败");

		g_downloadFinished = true;
	} catch (...) {
		g_downloadFailed = true;
	}
}

