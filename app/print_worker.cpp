#include "print_job.h"
#include "core/platform.h"
#include <objbase.h>
#include <algorithm>

namespace lpdf {
namespace {
// 每次调用独占一块页文件映射。命令行只传随机名称，打印机名和驱动私有数据不落盘。
constexpr std::wstring_view prefix=L"Local\\LumenPDF.Printer.";
struct Exchange {
    wchar_t printer[1024];
    unsigned char mode[2*65535]; // dmSize / dmDriverExtra 均为 WORD
    DWORD length,preferences,landscape,fromPrinter;
    float width,height,left,top,right,bottom;
    PrinterResult result;
};
struct Mapping {
    HANDLE handle{};
    Exchange* data{};
    explicit Mapping(HANDLE h):handle(h){
        if(h)data=static_cast<Exchange*>(MapViewOfFile(h,FILE_MAP_WRITE,0,0,sizeof(Exchange)));
    }
    ~Mapping(){if(data)UnmapViewOfFile(data);if(handle)CloseHandle(handle);}
    Mapping(const Mapping&)=delete;
    Mapping& operator=(const Mapping&)=delete;
};
}

PrinterReply RunPrinterWorker(const std::wstring& printer,const std::vector<unsigned char>& mode,
                             bool preferences,bool landscape,const Cancel& cancel){
    GUID id{};wchar_t guid[40]{};
    if(FAILED(CoCreateGuid(&id))||!StringFromGUID2(id,guid,40))return {};
    const auto name=std::wstring(prefix)+guid;
    HANDLE memory=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Exchange),name.c_str());
    const bool exists=GetLastError()==ERROR_ALREADY_EXISTS;
    Mapping mapping(memory);
    auto* p=mapping.data;
    if(!p||exists||printer.size()>=std::size(p->printer)||mode.size()>sizeof(p->mode))return {};
    wcscpy_s(p->printer,printer.c_str());
    std::copy(mode.begin(),mode.end(),p->mode);p->length=static_cast<DWORD>(mode.size());
    p->preferences=preferences;p->landscape=landscape;
    // 自动查询有时限。交互窗口等用户确认或取消，关闭预览也会取消整个作业。
    if(RunProcess(ExecutablePath(),{L"--printer-worker",name},cancel,preferences?0:10,{},preferences)!=0)return {};
    if(p->length>sizeof(p->mode)||p->printer[std::size(p->printer)-1])return {};
    PrinterReply reply;
    reply.result=p->result;
    reply.paper.printer=p->printer;
    if(reply.result==PrinterResult::Accepted){
        if(preferences)reply.devMode.assign(p->mode,p->mode+p->length);
        else reply.paper={p->width,p->height,p->left,p->top,p->right,p->bottom,p->printer,p->fromPrinter!=0};
    }
    return reply;
}

int PrinterWorkerMain(std::wstring_view name){
    if(!name.starts_with(prefix)||name.size()!=prefix.size()+38)return 1;
    Mapping mapping(OpenFileMappingW(FILE_MAP_WRITE,FALSE,std::wstring(name).c_str()));
    auto* p=mapping.data;
    if(!p||p->length>sizeof(p->mode)||p->printer[std::size(p->printer)-1])return 1;
    try{
        std::wstring printer=p->printer;
        if(printer.empty())printer=DefaultPrinterName();
        if(printer.empty()){p->result=PrinterResult::NoPrinter;return 0;}
        if(printer.size()>=std::size(p->printer))return 1;
        wcscpy_s(p->printer,printer.c_str());
        std::vector<unsigned char> mode(p->mode,p->mode+p->length);
        if(p->preferences){
            p->result=EditPrinterPreferences(printer,mode,p->landscape!=0);
            if(p->result!=PrinterResult::Accepted)return 0;
            if(mode.size()>sizeof(p->mode))return 1;
            std::copy(mode.begin(),mode.end(),p->mode);p->length=static_cast<DWORD>(mode.size());
        }else{
            const auto paper=QueryPaper(printer,mode);
            p->width=paper.width;p->height=paper.height;p->left=paper.left;p->top=paper.top;
            p->right=paper.right;p->bottom=paper.bottom;p->fromPrinter=paper.fromPrinter;
            p->result=PrinterResult::Accepted;
        }
        return 0;
    }catch(...){return 1;}
}
}
