// updater.h
#pragma once
#include <string>
#include <atomic>

// 供 GUI.cpp 和 downloader.cpp 共享的状态与进度变量
extern std::atomic<bool> g_downloadFinished;
extern std::atomic<bool> g_downloadFailed;
extern std::atomic<unsigned long> g_downloadProgress; // 已下载字节数
extern std::atomic<unsigned long> g_downloadTotal;    // 文件总字节数

// 声明在 GUI.cpp 中已有的 SHA256 校验函数（确保 GUI.cpp 里该函数没有加 static）
bool verify_sha256(const std::string& filePath, const std::string& expectedHex);

// 声明更新函数
void DoRealUpdate();

