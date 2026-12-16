#pragma once
#include "core/conversion.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <deque>
#include <mutex>
#include <thread>
namespace lpdf {
struct Engine {
    Document document; Converter converter; bool open{};
    // 内存文档与磁盘上这一版源文件一致时的缓存身份（thumbcache::FileIdentity）；恢复文档、转换所得或读取期间文件变化时为空。
    // 只在引擎线程读写；是否已修改另看 document.Dirty()。
    std::wstring cacheIdentity;
};
class Worker {
public:
    Worker()=default;
    ~Worker(){Stop();if(thread_.joinable())thread_.join();}
    void Stop(){
        {std::lock_guard lock(mutex_);stopping_=true;important_.clear();render_.clear();deferred_.clear();background_.clear();
            if(!thread_.joinable())finished_.store(true);}
        wake_.notify_one();
    }
    bool Finished()const{return finished_.load();}
    // 先 Stop()，再等待线程在限时内结束（当前任务返回、Engine 已在自己的线程上析构）。
    bool WaitFinished(std::chrono::milliseconds limit)const{
        const auto deadline=std::chrono::steady_clock::now()+limit;
        while(!finished_.load()){if(std::chrono::steady_clock::now()>=deadline)return false;std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        return true;
    }
    void Submit(std::function<void(Engine&)> job,bool priority=true){
        {std::lock_guard lock(mutex_);if(stopping_)return;StartLocked();(priority?important_:render_).push_back(std::move(job));active_=Clock::now();}
        wake_.notify_one();
    }
    // 主视图图块全部画完后执行（正文先行页面的批注 / 链接补全），但先于侧栏缩略图。
    void SubmitDeferred(std::function<void(Engine&)> job){
        {std::lock_guard lock(mutex_);if(stopping_)return;StartLocked();deferred_.push_back(std::move(job));}
        wake_.notify_one();
    }
    // 最低优先级：只在其他队列都为空时执行（侧栏缩略图等，不能挡住主视图的首屏）。
    void SubmitBackground(std::function<void(Engine&)> job){
        {std::lock_guard lock(mutex_);if(stopping_)return;StartLocked();background_.push_back(std::move(job));}
        wake_.notify_one();
    }
private:
    // A vacant tab / home screen owns no engine thread until it receives work.
    void StartLocked(){if(!thread_.joinable())thread_=std::thread([this]{Run();});}
    // deferred_ / background_ 只在前台队列（important_、render_）静止 kIdleGrace 之后才执行：打开或翻页后，
    // 界面要等下一帧布局才提交图块，这段空档里若先拿起一个不可中断的数秒任务（完整加载批注极多的页面、
    // 大图纸缩略图），首屏就会被它挡住。
    void Run(){
        { Engine engine;
        for(;;){
            std::function<void(Engine&)> job;bool foreground=false;
            {std::unique_lock lock(mutex_);
                for(;;){
                    wake_.wait(lock,[&]{return stopping_||!important_.empty()||!render_.empty()||!deferred_.empty()||!background_.empty();});
                    if(stopping_)break;
                    if(!important_.empty()||!render_.empty()){auto& queue=!important_.empty()?important_:render_;job=std::move(queue.front());queue.pop_front();foreground=true;break;}
                    const auto ready=active_+kIdleGrace;
                    if(Clock::now()>=ready){auto& queue=!deferred_.empty()?deferred_:background_;job=std::move(queue.front());queue.pop_front();break;}
                    wake_.wait_until(lock,ready,[&]{return stopping_||!important_.empty()||!render_.empty();});
                }
                if(stopping_)break;
            }
            try{job(engine);}catch(...){/* Each job reports its own failures. Keep the worker alive. */}
            if(foreground){std::lock_guard lock(mutex_);active_=Clock::now();}
        }
        } // Engine and MuPDF context die on their owning thread.
        finished_.store(true);
    }
    using Clock=std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds kIdleGrace{250};
    Clock::time_point active_{};
    std::atomic_bool finished_{};
    std::mutex mutex_;std::condition_variable wake_;
    std::deque<std::function<void(Engine&)>> important_,render_,deferred_,background_;
    bool stopping_{};std::thread thread_;
};
}
