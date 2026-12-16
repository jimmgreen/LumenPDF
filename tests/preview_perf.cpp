#include "document.h"
#include <windows.h>
#include <psapi.h>
#include <cstdio>
#include <chrono>
#include <memory>
int wmain(int argc,wchar_t** argv){
 if(argc<2)return 2;
 using Clock=std::chrono::steady_clock;
 auto start=Clock::now();auto ms=[&]{return std::chrono::duration<double,std::milli>(Clock::now()-start).count();};
 if(argc>3&&!wcscmp(argv[1],L"tabs")){
  std::vector<std::unique_ptr<lpdf::Document>> docs;std::vector<unsigned> hashes;
  auto draw=[](lpdf::Document& doc){auto g=doc.PreviewGeometry(0);auto b=doc.Render(0,1024.f/(g.width>g.height?g.width:g.height));unsigned h=0;for(auto x:b.bgra)h=h*31+x;return h;};
  auto report=[&](const char* phase){PROCESS_MEMORY_COUNTERS_EX m{};m.cb=sizeof m;
   if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof m))return false;
   printf("%s docs=%zu private=%.1f working=%.1f time=%.1fms\n",phase,docs.size(),m.PrivateUsage/1048576.,m.WorkingSetSize/1048576.,ms());return true;};
  for(int i=2;i<argc;i++){auto& doc=*docs.emplace_back(std::make_unique<lpdf::Document>());doc.Open(argv[i]);hashes.push_back(draw(doc));}
  if(!report("loaded"))return 3;
  for(size_t i=0;i+1<docs.size();i++)docs[i]->ReleaseMemory();
  if(!report("idle"))return 3;
  for(size_t i=0;i<docs.size();i++)if(draw(*docs[i])!=hashes[i])return 5;
  return report("verified")?0:3;
 }
 lpdf::Document d;
 if(argc==3 && !wcscmp(argv[2],L"overlimit")){
  try{d.Open(argv[1]);}catch(const std::runtime_error& ex){puts(ex.what());return std::string(ex.what()).find("8 GiB")==std::string::npos?7:0;}
  return 8;
 }
 if(argc==3 && !wcscmp(argv[2],L"stress")){
  auto report=[&](int i,unsigned hash){PROCESS_MEMORY_COUNTERS_EX m{};m.cb=sizeof m;
   if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof m))return false;
   printf("%d %.0fms private=%.1f working=%.1f peak=%.1f hash=%u\n",i,ms(),m.PrivateUsage/1048576.,m.WorkingSetSize/1048576.,m.PeakWorkingSetSize/1048576.,hash);return true;};
  unsigned hash=0;
  for(int i=0;i<=100;i++){
   d.Open(argv[1]);int n=d.PageCountForPreview();
   for(int j=0;j<(i?1:30);j++){
    auto g=d.PreviewGeometry(j%n);auto b=d.Render(j%n,768.f/(g.width>g.height?g.width:g.height));
    if(b.bgra.empty())return 4;for(auto x:b.bgra)hash=hash*31+x;
   }
   if(!i&&!report(-1,hash))return 3;
   d.Close();if(i%25==0&&!report(i,hash))return 3;
  }return 0;
 }
 if(argc==3&&!wcscmp(argv[2],L"annotations")){
  d.Open(argv[1]);auto items=d.Annotations(0);printf("annotations=%zu ms=%.2f\n",items.size(),ms());return items.size()==10000?0:9;
 }
 if(argc==3&&(!wcscmp(argv[2],L"400")||!wcscmp(argv[2],L"800"))){
  d.Open(argv[1]);float scale=argv[2][0]==L'4'?5.33f:8.f;auto g=d.PreviewGeometry(0);
  double first=0;unsigned expected=0;const float edge=768.f/scale;
  if(GetEnvironmentVariableW(L"LPDF_COMPARE_TILES",nullptr,0)&&scale<6&&d.LargeImagePreview(0)){
   const auto begin=ms();unsigned fast=0;
   for(int i=0;i<9;i++){
    int j=i%8;auto tile=d.Render(0,scale,lpdf::Rect{g.originX+(j%4)*edge,g.originY+(j/4)*edge,edge,edge},-1,true,false,nullptr,true);
    if(tile.bgra.empty())return 14;
    if(!i)for(auto x:tile.bgra)fast=fast*31+x;
   }
   printf("motion9=%.2f firstHash=%u\n",ms()-begin,fast);
  }
  for(int i=0;i<9;i++){
   int j=i%8;auto tile=d.Render(0,scale,lpdf::Rect{g.originX+(j%4)*edge,g.originY+(j/4)*edge,edge,edge},-1,true);
   if(tile.width<768||tile.width>770||tile.height<768||tile.height>770)return 10;
   if(!i)first=ms();
   if(GetEnvironmentVariableW(L"LPDF_COMPARE_TILES",nullptr,0)&&scale<6){
    wchar_t name[64];swprintf_s(name,L"tile-%d.bgra",i);FILE* fp=nullptr;
    if(_wfopen_s(&fp,name,L"wb"))return 12;
    const auto written=fwrite(tile.bgra.data(),1,tile.bgra.size(),fp);fclose(fp);
    if(written!=tile.bgra.size())return 13;
   }
   {unsigned hash=0;for(auto x:tile.bgra)hash=hash*31+x;printf("%u ",hash);if(i==8&&hash!=expected)return 11;if(i==0)expected=hash;}
  }
  PROCESS_MEMORY_COUNTERS m{};if(!GetProcessMemoryInfo(GetCurrentProcess(),&m,sizeof m))return 3;
  printf("scale=%.2f first=%.2f nine=%.2f peak=%.1f hash=%u\n",scale,first,ms(),m.PeakWorkingSetSize/1048576.,expected);return 0;
 }
 if(argc==3&&!wcscmp(argv[2],L"reuse")){
  d.OpenForPreview(argv[1]);auto g=d.PreviewGeometry(0);auto view=d.Render(0,1536.f/g.height);
  printf("eligible=%d ",int(d.LargeImagePreview(0)));double begin=ms();auto thumb=lpdf::PreviewThumbnail(view,240,300);double scaled=ms();
  auto ref=d.Render(0,300.f/g.height);double direct=ms();
  if(thumb.width!=ref.width||thumb.height!=ref.height||thumb.bgra.empty())return 6;
  double diff=0;for(size_t i=0;i<thumb.bgra.size();i++)diff+=abs(int(thumb.bgra[i])-ref.bgra[i]);
  printf("reuse=%.2f direct=%.2f meanBGRA=%.2f\n",scaled-begin,direct-scaled,diff/thumb.bgra.size());return 0;
 }
 if(argc==3&&!wcscmp(argv[2],L"progressive")){
  d.OpenForPreview(argv[1]);auto g=d.PreviewGeometry(0);float edge=g.width>g.height?g.width:g.height;
  auto lowRes=d.Render(0,512.f/edge);double first=ms();auto final=d.Render(0,1536.f/edge);double done=ms();
  unsigned h=0;for(auto x:final.bgra)h=h*31+x;
  printf("preview=%.2f final=%.2f hash=%u\n",first,done,h);return lowRes.bgra.empty()||final.bgra.empty();
 }
 if(argc>2)d.Open(argv[1]);else d.OpenForPreview(argv[1]);double opened=ms();
 lpdf::DocumentInfo full; lpdf::PageInfo g{};int n;
 if(argc==3){full=d.Info();n=int(full.pages.size());g=full.pages.at(0);}else{n=d.PageCountForPreview();g=d.PreviewGeometry(0);}
 double ready=ms();auto b=d.Render(0,1536.f/(g.width>g.height?g.width:g.height));double drawn=ms();
 PROCESS_MEMORY_COUNTERS m{};if(!GetProcessMemoryInfo(GetCurrentProcess(),&m,sizeof m))return 3;
 unsigned hash=0;for(auto x:b.bgra)hash=hash*31+x;
 printf("%s pages=%d open=%.2f ready=%.2f rendered=%.2f ms peak=%.1f MiB %dx%d hash=%u\n",argc==3?"full":argc>3?"base":"lazy",n,opened,ready,drawn,m.PeakWorkingSetSize/1048576.,b.width,b.height,hash);
 return b.bgra.empty();
}