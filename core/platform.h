#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>
namespace lpdf {
namespace fs = std::filesystem;
struct Cancelled {};
using Cancel = std::shared_ptr<std::atomic_bool>;
// Tile renders can register a MuPDF-cookie abort callback. Cancellation runs
// listeners synchronously so obsolete work stops without a polling thread.
class RenderCancel {
public:
    using ListenerId=uint64_t;
    bool load(std::memory_order order=std::memory_order_seq_cst) const noexcept { return cancelled_.load(order); }
    void Cancel() noexcept {
        if(cancelled_.exchange(true,std::memory_order_acq_rel))return;
        std::lock_guard lock(mutex_);
        for(auto& entry:listeners_)try{entry.second();}catch(...){}
    }
    ListenerId Subscribe(std::function<void()> listener) {
        if(!listener)return 0;
        std::lock_guard lock(mutex_);
        if(cancelled_.load(std::memory_order_acquire)){try{listener();}catch(...){}return 0;}
        const auto id=++nextListener_;
        listeners_.emplace_back(id,std::move(listener));
        return id;
    }
    void Unsubscribe(ListenerId id) noexcept {
        if(!id)return;
        std::lock_guard lock(mutex_);
        for(auto it=listeners_.begin();it!=listeners_.end();++it)
            if(it->first==id){listeners_.erase(it);break;}
    }
private:
    std::atomic_bool cancelled_{};
    std::mutex mutex_;
    std::vector<std::pair<ListenerId,std::function<void()>>> listeners_;
    ListenerId nextListener_{};
};
using RenderCancelToken=std::shared_ptr<RenderCancel>;
inline void CheckCancel(const Cancel& c) { if (c && c->load()) throw Cancelled{}; }
std::string Utf8(std::wstring_view s);
std::wstring Wide(std::string_view s);
std::vector<unsigned char> ReadBytes(const fs::path& path);
void WriteBytes(const fs::path& path, const std::vector<unsigned char>& bytes);
fs::path UniquePath(const fs::path& directory, std::wstring_view suffix);
void AtomicReplace(const fs::path& temporary, const fs::path& destination);
fs::path ExecutablePath();
std::wstring QuoteArg(std::wstring_view argument);
int RunProcess(const fs::path& executable, const std::vector<std::wstring>& arguments,
               const Cancel& cancel, unsigned timeoutSeconds = 120,
               const fs::path& ownedWordRecord = {}, bool interactive = false);
struct TempDirectory {
    fs::path path;
    TempDirectory();
    ~TempDirectory();
    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;
};
}

