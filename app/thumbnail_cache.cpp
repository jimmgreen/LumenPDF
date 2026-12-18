#include "thumbnail_cache.h"
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>
#pragma comment(lib, "windowscodecs.lib")

namespace lpdf::thumbcache {
namespace {
using Microsoft::WRL::ComPtr;

constexpr char Magic[4]{'L','P','T','C'};
constexpr uint32_t FormatVersion=2; // 旧缩略图可能已经把错位的 CFF 字形画进了图片。
constexpr uint64_t MaxEntryBytes=64ull<<20;     // 单个条目读取上限，防止异常文件占满内存
constexpr uint32_t MaxSide=16384;
constexpr int TrimEvery=32;                      // 每累计这么多次写入整理一次（首次写入也整理一次）
constexpr uint64_t StaleTemp=36000000000ull;     // 遗留临时文件超过 1 小时即清理（100ns 单位）

#pragma pack(push,1)
struct Header {
    char magic[4];
    uint32_t version, keyChars;
    int32_t pages;
    uint32_t flags, width, height, pngBytes;
};
#pragma pack(pop)
constexpr uint32_t FlagLocked=1;

std::mutex stateMutex;
fs::path root;
bool rootSet=false;
Limits limits;
std::mutex trimMutex;
std::atomic<int> writes{0};
std::atomic<uint64_t> tempCounter{0};

// 后台线程可能尚未初始化 COM；已按其他模型初始化时（RPC_E_CHANGED_MODE）COM 仍可用，只是不必配对释放。
struct ComScope {
    HRESULT hr;
    ComScope():hr(CoInitializeEx(nullptr,COINIT_MULTITHREADED)){}
    ~ComScope(){if(SUCCEEDED(hr))CoUninitialize();}
    ComScope(const ComScope&)=delete;ComScope& operator=(const ComScope&)=delete;
};
ComPtr<IWICImagingFactory> Factory(){
    ComPtr<IWICImagingFactory> factory;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))return {};
    return factory;
}
uint64_t Now(){FILETIME t{};GetSystemTimeAsFileTime(&t);return (static_cast<uint64_t>(t.dwHighDateTime)<<32)|t.dwLowDateTime;}
uint64_t Join(DWORD high,DWORD low){return (static_cast<uint64_t>(high)<<32)|low;}
std::wstring FileName(const std::wstring& key){
    uint64_t hash=14695981039346656037ull;   // FNV-1a 64
    for(const wchar_t ch:key){hash^=static_cast<uint16_t>(ch);hash*=1099511628211ull;}
    wchar_t text[17]{};
    for(int i=15;i>=0;--i){text[i]=L"0123456789abcdef"[hash&15];hash>>=4;}
    return std::wstring(text)+L".lpc";
}
fs::path DefaultRoot(){
    PWSTR local=nullptr;fs::path result;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local)))result=fs::path(local)/L"LumenPDF"/L"Cache"/L"thumbs-v1";
    CoTaskMemFree(local);return result;
}
Limits CurrentLimits(){std::lock_guard lock(stateMutex);return limits;}

bool EncodePng(const Bitmap& bitmap,std::vector<unsigned char>& out){
    if(bitmap.width<=0||bitmap.height<=0||bitmap.stride<bitmap.width*4||
       bitmap.bgra.size()<static_cast<size_t>(bitmap.stride)*static_cast<size_t>(bitmap.height))return false;
    ComScope com;auto factory=Factory();if(!factory)return false;
    const UINT width=static_cast<UINT>(bitmap.width),height=static_cast<UINT>(bitmap.height);
    ComPtr<IWICBitmap> source;
    if(FAILED(factory->CreateBitmapFromMemory(width,height,GUID_WICPixelFormat32bppBGRA,static_cast<UINT>(bitmap.stride),
        static_cast<UINT>(bitmap.bgra.size()),const_cast<BYTE*>(bitmap.bgra.data()),&source)))return false;
    // 页面位图底色不透明（渲染时先清成白色），存 24 位即可，体积小约四分之一。
    ComPtr<IWICBitmapSource> rgb;if(FAILED(WICConvertBitmapSource(GUID_WICPixelFormat24bppBGR,source.Get(),&rgb)))return false;
    ComPtr<IStream> stream;if(FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&stream)))return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if(FAILED(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder))||FAILED(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache)))return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    if(FAILED(encoder->CreateNewFrame(&frame,nullptr))||FAILED(frame->Initialize(nullptr))||FAILED(frame->SetSize(width,height)))return false;
    WICPixelFormatGUID format=GUID_WICPixelFormat24bppBGR;
    if(FAILED(frame->SetPixelFormat(&format))||FAILED(frame->WriteSource(rgb.Get(),nullptr))||FAILED(frame->Commit())||FAILED(encoder->Commit()))return false;
    STATSTG stat{};HGLOBAL memory=nullptr;
    if(FAILED(stream->Stat(&stat,STATFLAG_NONAME))||FAILED(GetHGlobalFromStream(stream.Get(),&memory)))return false;
    const auto size=static_cast<size_t>(stat.cbSize.QuadPart);
    const auto* data=static_cast<const unsigned char*>(GlobalLock(memory));if(!data)return false;
    out.assign(data,data+size);GlobalUnlock(memory);return !out.empty();
}
bool DecodePng(const unsigned char* data,size_t size,uint32_t width,uint32_t height,Bitmap& out){
    ComScope com;auto factory=Factory();if(!factory)return false;
    ComPtr<IWICStream> stream;
    if(FAILED(factory->CreateStream(&stream))||FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data),static_cast<DWORD>(size))))return false;
    ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;
    if(FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder))||FAILED(decoder->GetFrame(0,&frame)))return false;
    ComPtr<IWICBitmapSource> bgra;if(FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA,frame.Get(),&bgra)))return false;
    UINT w=0,h=0;if(FAILED(bgra->GetSize(&w,&h))||w!=width||h!=height||!w||!h)return false;
    Bitmap result;result.width=static_cast<int>(w);result.height=static_cast<int>(h);result.stride=result.width*4;
    result.bgra.resize(static_cast<size_t>(result.stride)*h);
    if(FAILED(bgra->CopyPixels(nullptr,static_cast<UINT>(result.stride),static_cast<UINT>(result.bgra.size()),result.bgra.data())))return false;
    out=std::move(result);return true;
}
enum class Read {Hit,Miss,Corrupt};
Read Parse(const std::vector<unsigned char>& bytes,const std::wstring& key,Entry& entry){
    if(bytes.size()<sizeof(Header))return Read::Corrupt;
    Header header{};std::memcpy(&header,bytes.data(),sizeof header);
    if(std::memcmp(header.magic,Magic,4)!=0||header.version!=FormatVersion)return Read::Corrupt;
    const uint64_t keyBytes=static_cast<uint64_t>(header.keyChars)*sizeof(wchar_t);
    if(sizeof(Header)+keyBytes+header.pngBytes!=bytes.size())return Read::Corrupt;
    if(header.pngBytes&&(header.width==0||header.height==0||header.width>MaxSide||header.height>MaxSide))return Read::Corrupt;
    std::wstring stored(header.keyChars,L'\0');
    if(keyBytes)std::memcpy(stored.data(),bytes.data()+sizeof(Header),static_cast<size_t>(keyBytes));
    if(stored!=key)return Read::Miss;   // 文件名哈希碰撞：不是本条目，也不是损坏
    Entry result;result.pages=header.pages;result.locked=(header.flags&FlagLocked)!=0;
    if(header.pngBytes&&!DecodePng(bytes.data()+sizeof(Header)+keyBytes,header.pngBytes,header.width,header.height,result.bitmap))return Read::Corrupt;
    entry=std::move(result);return Read::Hit;
}
}

std::wstring FileIdentity(const fs::path& file){
    if(file.empty())return {};
    DWORD length=GetFullPathNameW(file.c_str(),0,nullptr,nullptr);if(!length)return {};
    std::wstring full(length,L'\0');
    length=GetFullPathNameW(file.c_str(),length,full.data(),nullptr);if(!length||length>=full.size())return {};
    full.resize(length);std::replace(full.begin(),full.end(),L'/',L'\\');
    // Windows 路径不区分大小写：统一转小写，避免“同一文件不同写法”各存一份。
    std::wstring lower(full.size(),L'\0');
    if(!LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,full.c_str(),static_cast<int>(full.size()),lower.data(),static_cast<int>(lower.size()),nullptr,nullptr,0))lower=full;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if(!GetFileAttributesExW(full.c_str(),GetFileExInfoStandard,&data)||(data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY))return {};
    return L"v1|"+lower+L"|"+std::to_wstring(Join(data.nFileSizeHigh,data.nFileSizeLow))+L"|"+
        std::to_wstring(Join(data.ftLastWriteTime.dwHighDateTime,data.ftLastWriteTime.dwLowDateTime));
}
std::wstring Key(const std::wstring& identity,const std::wstring& purpose){
    return identity.empty()?std::wstring{}:identity+L"|"+purpose;
}

std::optional<Entry> Load(const std::wstring& key){
    const auto dir=Root();if(key.empty()||dir.empty())return std::nullopt;
    const auto file=dir/FileName(key);
    HANDLE handle=CreateFileW(file.c_str(),GENERIC_READ|FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return std::nullopt;
    Read result=Read::Corrupt;Entry entry;
    LARGE_INTEGER size{};
    if(GetFileSizeEx(handle,&size)&&size.QuadPart>0&&static_cast<uint64_t>(size.QuadPart)<=MaxEntryBytes){
        std::vector<unsigned char> bytes(static_cast<size_t>(size.QuadPart));DWORD read=0;
        if(ReadFile(handle,bytes.data(),static_cast<DWORD>(bytes.size()),&read,nullptr)&&read==bytes.size())result=Parse(bytes,key,entry);
    }
    // 命中即刷新修改时间：整理时按它淘汰最久未用的条目。
    if(result==Read::Hit){FILETIME now{};GetSystemTimeAsFileTime(&now);SetFileTime(handle,nullptr,nullptr,&now);}
    CloseHandle(handle);
    if(result==Read::Corrupt)DeleteFileW(file.c_str());
    if(result!=Read::Hit)return std::nullopt;
    return entry;
}

bool Store(const std::wstring& key,const Entry& entry){
    const auto dir=Root();if(key.empty()||dir.empty())return false;
    std::vector<unsigned char> png;
    if(!entry.bitmap.bgra.empty()&&(entry.bitmap.width>static_cast<int>(MaxSide)||entry.bitmap.height>static_cast<int>(MaxSide)||!EncodePng(entry.bitmap,png)))return false;
    Header header{};std::memcpy(header.magic,Magic,4);header.version=FormatVersion;
    header.keyChars=static_cast<uint32_t>(key.size());header.pages=entry.pages;header.flags=entry.locked?FlagLocked:0;
    if(!png.empty()){header.width=static_cast<uint32_t>(entry.bitmap.width);header.height=static_cast<uint32_t>(entry.bitmap.height);}
    header.pngBytes=static_cast<uint32_t>(png.size());
    std::vector<unsigned char> bytes(sizeof header+key.size()*sizeof(wchar_t)+png.size());
    std::memcpy(bytes.data(),&header,sizeof header);
    if(!key.empty())std::memcpy(bytes.data()+sizeof header,key.data(),key.size()*sizeof(wchar_t));
    if(!png.empty())std::memcpy(bytes.data()+sizeof header+key.size()*sizeof(wchar_t),png.data(),png.size());
    if(bytes.size()>MaxEntryBytes)return false;
    std::error_code error;fs::create_directories(dir,error);
    const auto name=FileName(key);const auto target=dir/name;
    const auto temp=dir/(name+L"."+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(++tempCounter)+L".tmp");
    HANDLE handle=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return false;
    DWORD written=0;const bool ok=WriteFile(handle,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)&&written==bytes.size();
    CloseHandle(handle);
    // 其他线程/进程正在替换同一条目时可能短暂冲突，稍后重试几次。
    bool moved=false;
    for(int attempt=0;ok&&!moved&&attempt<4;++attempt){moved=MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING)!=0;if(!moved)Sleep(2);}
    if(!moved){DeleteFileW(temp.c_str());return false;}
    const int count=++writes;
    if(count==1||count%TrimEvery==0)Trim(CurrentLimits());
    return true;
}

int Trim(Limits trim){
    const auto dir=Root();if(dir.empty())return 0;
    std::lock_guard lock(trimMutex);
    struct Item {fs::path path;uint64_t bytes{},time{};};
    std::vector<Item> items;uint64_t total=0;const uint64_t now=Now();
    WIN32_FIND_DATAW data{};
    HANDLE find=FindFirstFileExW((dir/L"*").c_str(),FindExInfoBasic,&data,FindExSearchNameMatch,nullptr,FIND_FIRST_EX_LARGE_FETCH);
    if(find==INVALID_HANDLE_VALUE)return 0;
    do{
        if(data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
        const std::wstring name=data.cFileName;
        const uint64_t bytes=Join(data.nFileSizeHigh,data.nFileSizeLow),time=Join(data.ftLastWriteTime.dwHighDateTime,data.ftLastWriteTime.dwLowDateTime);
        if(name.ends_with(L".tmp")){if(now>time&&now-time>StaleTemp)DeleteFileW((dir/name).c_str());continue;}
        if(!name.ends_with(L".lpc"))continue;
        items.push_back({dir/name,bytes,time});total+=bytes;
    }while(FindNextFileW(find,&data));
    FindClose(find);
    if(total<=trim.maxBytes)return 0;
    std::sort(items.begin(),items.end(),[](const Item& a,const Item& b){return a.time<b.time;});
    int removed=0;
    for(const auto& item:items){
        if(total<=trim.trimTo)break;
        if(DeleteFileW(item.path.c_str())){total-=item.bytes;++removed;}
    }
    return removed;
}

void SetRoot(const fs::path& path){std::lock_guard lock(stateMutex);root=path;rootSet=true;}
fs::path Root(){
    std::lock_guard lock(stateMutex);
    if(!rootSet){root=DefaultRoot();rootSet=true;}
    return root;
}
void SetLimits(Limits value){std::lock_guard lock(stateMutex);limits=value;}
}
