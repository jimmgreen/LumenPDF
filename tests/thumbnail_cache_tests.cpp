// 缩略图磁盘缓存：文件身份、往返无损、键校验、损坏自愈、临时文件清理、按最久未用淘汰、禁用与并发。
#include "app/thumbnail_cache.h"
#include <windows.h>
#include <atomic>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace tc = lpdf::thumbcache;
namespace fs = std::filesystem;
static int assertions=0;
static void Check(bool value,const char* what){++assertions;if(!value)throw std::runtime_error(what);}

static lpdf::Bitmap Pattern(int w,int h,int seed){
    lpdf::Bitmap b;b.width=w;b.height=h;b.stride=w*4;b.bgra.resize(static_cast<size_t>(b.stride)*h);
    uint32_t state=static_cast<uint32_t>(seed)*2654435761u+1;
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        auto* p=&b.bgra[static_cast<size_t>(y)*b.stride+x*4];
        state=state*1664525u+1013904223u;   // 噪声图：PNG 压不小，便于控制条目体积
        p[0]=static_cast<unsigned char>(state>>24);p[1]=static_cast<unsigned char>(state>>16);p[2]=static_cast<unsigned char>(x*7+y);p[3]=255;
    }
    return b;
}
static std::vector<fs::path> Entries(const fs::path& dir,const wchar_t* ext=L".lpc"){
    std::vector<fs::path> files;std::error_code error;
    for(const auto& item:fs::directory_iterator(dir,error))if(item.path().extension()==ext)files.push_back(item.path());
    return files;
}
static void SetTime(const fs::path& file,uint64_t time){
    HANDLE h=CreateFileW(file.c_str(),FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    Check(h!=INVALID_HANDLE_VALUE,"cannot open cache file to set time");
    FILETIME t{static_cast<DWORD>(time),static_cast<DWORD>(time>>32)};SetFileTime(h,nullptr,nullptr,&t);CloseHandle(h);
}
static uint64_t Now(){FILETIME t{};GetSystemTimeAsFileTime(&t);return (static_cast<uint64_t>(t.dwHighDateTime)<<32)|t.dwLowDateTime;}

int main(int argc,char** argv){
    try{
        const fs::path base=argc>1?fs::path(argv[1]):fs::temp_directory_path()/L"lumenpdf-thumbnail-cache-tests";
        std::error_code error;fs::remove_all(base,error);fs::create_directories(base);
        const auto dir=base/L"缓存";tc::SetRoot(dir);
        Check(tc::Root()==dir,"root override ignored");

        // 文件身份：大小写 / 分隔符不同视为同一文件；内容变化后身份随之变化；不存在的文件没有身份。
        const auto source=base/L"样例 Doc.pdf";
        {std::ofstream(source,std::ios::binary)<<"%PDF-1.7 sample";}
        const auto id=tc::FileIdentity(source);
        Check(!id.empty()&&id.starts_with(L"v1|"),"identity missing");
        auto upper=source.wstring();for(auto& ch:upper)if(ch>=L'a'&&ch<=L'z')ch=static_cast<wchar_t>(ch-32);
        auto slashed=upper;for(auto& ch:slashed)if(ch==L'\\')ch=L'/';
        Check(tc::FileIdentity(upper)==id&&tc::FileIdentity(slashed)==id,"identity must ignore case and separators");
        Check(tc::FileIdentity(base/L"missing.pdf").empty()&&tc::FileIdentity({}).empty()&&tc::FileIdentity(base).empty(),"missing file or directory must have no identity");
        Check(tc::Key(L"",L"recent").empty(),"empty identity must give empty key");
        {std::ofstream(source,std::ios::binary|std::ios::app)<<" changed";}
        const auto changed=tc::FileIdentity(source);
        Check(!changed.empty()&&changed!=id,"identity must change with the file");

        // 往返无损（24 位 PNG + 不透明 alpha），附加字段保留；不同用途互不干扰。
        const auto key=tc::Key(changed,L"recent");
        const auto bitmap=Pattern(37,23,1);
        Check(!tc::Load(key),"empty cache must miss");
        Check(tc::Store(key,{bitmap,12,false}),"store failed");
        auto hit=tc::Load(key);
        Check(hit&&hit->pages==12&&!hit->locked,"fields lost");
        Check(hit->bitmap.width==37&&hit->bitmap.height==23&&hit->bitmap.stride==37*4&&hit->bitmap.bgra==bitmap.bgra,"pixels not preserved");
        Check(!tc::Load(tc::Key(changed,L"view:0"))&&!tc::Load(tc::Key(id,L"recent")),"other purpose or old file version must miss");
        // 覆盖写入同一键。
        const auto second=Pattern(20,30,2);
        Check(tc::Store(key,{second,13,false}),"overwrite failed");
        hit=tc::Load(key);Check(hit&&hit->pages==13&&hit->bitmap.bgra==second.bgra,"overwrite not visible");
        Check(Entries(dir).size()==1&&Entries(dir,L".tmp").empty(),"overwrite must leave exactly one entry and no temp file");

        // 只记标志不存图（需要密码的文件）。
        const auto lockedKey=tc::Key(changed,L"locked");
        Check(tc::Store(lockedKey,{{},0,true}),"store without bitmap failed");
        hit=tc::Load(lockedKey);Check(hit&&hit->locked&&hit->bitmap.bgra.empty(),"locked flag lost");

        // 损坏（截断）的条目：按未命中处理并删除，之后可重新写入。
        for(const auto& file:Entries(dir)){fs::resize_file(file,fs::file_size(file)/2);}
        Check(!tc::Load(key)&&!tc::Load(lockedKey),"truncated entry must miss");
        Check(Entries(dir).empty(),"corrupt entries must be deleted");
        Check(tc::Store(key,{bitmap,12,false})&&tc::Load(key),"re-store after corruption failed");
        // 垃圾内容同样自愈。
        {const auto file=Entries(dir).front();std::ofstream(file,std::ios::binary|std::ios::trunc)<<"garbage garbage garbage garbage garbage garbage";}
        Check(!tc::Load(key)&&Entries(dir).empty(),"garbage entry must be removed");

        // 遗留临时文件：超过 1 小时的清理，新的保留（可能正被其他进程写入）。
        const auto oldTemp=dir/L"0000000000000000.lpc.1-1.tmp",newTemp=dir/L"0000000000000000.lpc.1-2.tmp";
        {std::ofstream(oldTemp)<<"x";std::ofstream(newTemp)<<"x";}
        SetTime(oldTemp,Now()-2ull*36000000000ull);
        tc::Trim();
        Check(!fs::exists(oldTemp)&&fs::exists(newTemp),"stale temp cleanup wrong");
        fs::remove(newTemp);

        // 按最久未用淘汰：命中会刷新时间，被读过的旧条目保留，最旧的未读条目先删。
        std::vector<std::wstring> keys;uint64_t total=0;
        for(int i=0;i<10;++i){
            keys.push_back(tc::Key(changed,L"thumb:"+std::to_wstring(i)));
            Check(tc::Store(keys.back(),{Pattern(64,64,10+i),1,false}),"bulk store failed");
        }
        auto files=Entries(dir);Check(files.size()==10,"bulk entries missing");
        for(const auto& f:files)total+=fs::file_size(f);
        // 先全部设为很旧的时间，再按 0..9 依次读取（命中刷新时间），得到确定的新旧顺序。
        const uint64_t t0=Now()-100ull*36000000000ull;
        for(const auto& f:files)SetTime(f,t0);
        for(int i=0;i<10;++i){Check(tc::Load(keys[i]).has_value(),"bulk load failed");Sleep(20);}   // 按 0..9 依次刷新
        Check(tc::Load(keys[0]).has_value(),"touch failed");                                         // thumb:0 变成最新
        const uint64_t each=total/10;
        const int removed=tc::Trim({total-each/2,total-4*each});   // 超上限 → 删到约 6 条
        Check(removed>=4&&removed<=5,"trim removed an unexpected number of entries");
        Check(tc::Load(keys[0]).has_value(),"recently used entry must survive trimming");
        Check(!tc::Load(keys[1])&&!tc::Load(keys[2])&&!tc::Load(keys[3]),"least recently used entries must go first");
        Check(tc::Load(keys[9]).has_value(),"newest entry must survive");
        Check(tc::Trim({1ull<<40,1ull<<39})==0,"under-limit trim must not delete");

        // 并发：多线程同时读写同一键和不同键，不崩溃、不留下临时文件、最终可读。
        {
            std::vector<std::thread> threads;std::atomic<int> failures{0};
            for(int t=0;t<4;++t)threads.emplace_back([&,t]{
                for(int i=0;i<25;++i){
                    const auto shared=tc::Key(changed,L"shared");
                    tc::Store(shared,{Pattern(40,40,t),t,false});   // 并发替换偶发失败可接受（缓存静默放弃）
                    auto got=tc::Load(shared);if(got&&(got->bitmap.width!=40||got->pages<0||got->pages>3))++failures;
                    tc::Store(tc::Key(changed,L"own:"+std::to_wstring(t)+L":"+std::to_wstring(i)),{Pattern(8,8,i),i,false});
                }
            });
            for(auto& th:threads)th.join();
            Check(failures==0,"concurrent access failed");
            Check(tc::Load(tc::Key(changed,L"shared")).has_value(),"shared entry unreadable after concurrency");
            Check(Entries(dir,L".tmp").empty(),"temp files left behind");
        }

        // 禁用：不读不写。
        tc::SetRoot({});
        Check(!tc::Store(key,{bitmap,1,false})&&!tc::Load(key),"disabled cache must do nothing");
        tc::SetRoot(dir);

        fs::remove_all(base,error);
        std::cout<<"thumbnail cache tests passed ("<<assertions<<" assertions)\n";
        return 0;
    }catch(const std::exception& ex){std::cerr<<"FAILED after "<<assertions<<" assertions: "<<ex.what()<<"\n";return 1;}
}
