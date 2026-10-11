#pragma once
// 缩略图 / 预览图磁盘缓存：按“源文件路径 + 大小 + 修改时间 + 用途”命中，总量有上限（按最久未用淘汰）。
// 位置：%LOCALAPPDATA%\LumenPDF\Cache\thumbs-v1\。每个条目一个文件：头部（魔数、版本、完整键、附加字段）+ PNG。
// 线程安全：可在任意后台线程调用（内部按需初始化 COM）；不要在 UI 线程上调用 Load / Store。
#include "core/document.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace lpdf::thumbcache {
namespace fs = std::filesystem;

struct Entry {
    Bitmap bitmap;       // 可为空（例如只记录“需要密码”）
    int pages{};
    bool locked{};
};
struct Limits { uint64_t maxBytes{256ull<<20}, trimTo{192ull<<20}; };

// 源文件身份：“v1|规范化小写绝对路径|大小|修改时间(100ns)”；文件不存在或无法读取属性时返回空串。
std::wstring FileIdentity(const fs::path& file);
// 由文件身份和用途（如 L"recent"、L"view:3"、L"thumb:3:25:0:0:-1:0"）组成完整键；身份为空时返回空串。
std::wstring Key(const std::wstring& identity,const std::wstring& purpose);

// 命中返回条目，并刷新其“最近使用”时间；未命中、键不符或文件损坏（损坏的会被删除）返回空。
std::optional<Entry> Load(const std::wstring& key);
// 写入（先写临时文件再原子替换）；失败时静默返回 false，不影响调用方。
bool Store(const std::wstring& key,const Entry& entry);
// 总量超过上限时按最久未用删除到目标值，并清理遗留的临时文件；返回删除的条目数。
// Store 会在每个会话首次写入以及此后每累计若干次写入时自动调用。
int Trim(Limits limits = {});

// 缓存目录；传空路径则禁用缓存（冒烟测试用）。仅供启动时或测试中调用。
void SetRoot(const fs::path& root);
fs::path Root();
void SetLimits(Limits limits);
}
