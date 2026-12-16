#include "app/glass_sheet.h"
#include "core/document.h"
#include <lg/runtime/Tree.h>
#include <deque>
#include <future>
#include <iostream>

namespace {
using namespace lpdf;
void Check(bool ok,const char* message){
    if(!ok)throw std::runtime_error(message);
}

// 模拟真实对话框的消息队列，旧卡片和结果回调都由它调度。
int CheckDialog(float motion,bool reopen){
    lg::rt::Tree tree;
    auto theme=tree.GetTheme();theme.motion_scale=motion;tree.SetTheme(theme);
    tree.SetClientSize({800,600});
    auto& sheet=tree.EmplaceRoot<ui::Sheet>();
    std::deque<std::function<void()>> queue;
    sheet.post=[&](auto fn){queue.push_back(std::move(fn));};
    auto drain=[&]{
        while(!queue.empty()){
            auto fn=std::move(queue.front());queue.pop_front();fn();
        }
    };
    lg::WeakRef<lg::TextBox> amount;
    lg::WeakRef<ui::Choice> mode;
    DialogSpec spec;
    spec.title=L"拆分 PDF";
    spec.content=[&](lg::Panel& panel){
        mode=&panel.Add<ui::Choice>().AddItems({L"每 N 页一份",L"按顶层书签",L"按文件大小"}).SelectedIndex(0);
        amount=&panel.Add<lg::Input>(L"",lg::InputSize::Small).Text(L"2");
    };
    spec.primary={L"选择位置并拆分…",{}};
    spec.close={L"取消",{}};
    int pages=0;
    spec.on_result=[&](DialogResult result){
        Check(!sheet.IsOpen()&&result==DialogResult::Primary,"wrong dialog result");
        Check(amount&&mode,"split controls destroyed before result callback");
        Check(mode->SelectedIndex()==0,"split mode changed");
        if(reopen){
            DialogSpec next;next.title=L"下一步";
            sheet.Open(std::move(next));
            Check(amount&&mode,"opening next dialog invalidated previous inputs");
        }
        pages=std::stoi(amount->Text());
    };
    sheet.Open(std::move(spec));
    tree.Layout();sheet.FocusFirst();
    for(int i=0;i<40;++i)tree.Tick(.016f);
    Check(amount&&amount->Text()==L"2","default input");
    if(reopen){
        amount->Text(L"1");
        amount->Select(0,1);
        Check(tree.Char(L'2'),"editing the page count failed");
    }
    Check(sheet.Accept(),"cannot confirm split");
    Check(!pages,"dialog result should be queued");
    drain();
    Check(pages==2,"wrong pages per file");
    Check(sheet.IsOpen()==reopen,"wrong active dialog");
    if(reopen)sheet.Cancel();
    for(int i=0;i<40;++i)tree.Tick(.016f);
    drain();
    Check(!amount&&!mode&&!sheet.ChildCount(),"closed controls retained");
    std::cout<<"PASS split input motion="<<motion<<" reopen="<<reopen<<std::endl;
    return pages;
}

void CheckSplit(int pages){
    TempDirectory dir;
    Document doc;doc.New();
    for(int i=0;i<3;++i)doc.InsertBlank(i);
    const auto source=dir.path/L"四页.pdf";
    doc.Save(source);
    const auto original=ReadBytes(source);
    PageDecoration labels;labels.footer=L"P{page}P";doc.Decorate(labels);
    Check(doc.Info().outline.empty(),"fixture must not require bookmarks");
    const auto files=doc.Split(SplitMode::EveryPages,pages,dir.path,L"四页");
    Check(files.size()==2,"expected two files");
    for(int part=0;part<2;++part){
        Document result;result.Open(files[part]);
        Check(result.Info().pages.size()==2,"expected two pages per file");
        for(int page=0;page<2;++page){
            const auto label=L"P"+std::to_wstring(2*part+page+1)+L"P";
            Check(result.Text(page).find(label)!=std::wstring::npos,"unsaved page label or page order lost");
        }
    }
    Check(doc.Dirty()&&ReadBytes(source)==original,"split modified the source");
    std::cout<<"PASS 4 pages -> [1,2] [3,4], unsaved changes included, source unchanged\n";
}
}

int main(){
    try{
        lg::App::Init();
        CheckDialog(1,false);
        CheckDialog(1,true);
        CheckDialog(0,true);
        const int pages=CheckDialog(0,false);
        std::async(std::launch::async,CheckSplit,pages).get();
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
}
