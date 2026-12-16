// Standalone WARP comparison: direct full Gaussian vs the production shadow draw.
// Run with tests/shadow_pixels.cmd after building Release.
#include <d3d11.h>
#include <vector>
#include <stdexcept>
#include "engine/shadow.cpp"
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr){if(FAILED(hr))throw std::runtime_error("D2D operation failed");}
int main()try{
    ComPtr<ID3D11Device> d3d;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
          nullptr,0,D3D11_SDK_VERSION,&d3d,nullptr,nullptr));
    ComPtr<IDXGIDevice> dxgi;check(d3d.As(&dxgi));
    ComPtr<ID2D1Device> device;check(D2D1CreateDevice(dxgi.Get(),nullptr,&device));
    ComPtr<ID2D1DeviceContext> context;check(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&context));
    ComPtr<ID2D1DeviceContext2> dc;check(context.As(&dc));
    dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    lg::Painter painter;
    lg::ShadowCache reference;
    if(!lg::Ensure(reference,dc.Get()))return 2;
    unsigned worst=0;
    for(float scale:{1.f,1.25f,1.5f,2.f})for(float blur:{3.f,24.f,30.f}){
        const int w=int(std::lround(421*scale)),h=int(std::lround(595*scale));
        const int width=w+260,height=h+260;
        const lg::Color color{.15f,.2f,.23f,.42f};
        auto e=lg::Shadow(reference,w,h,2*scale,blur*.5f*scale,color);
        if(!e)return 3;
        auto bitmap=[&](D2D1_BITMAP_OPTIONS options){
            ComPtr<ID2D1Bitmap1> b;const auto props=D2D1::BitmapProperties1(options,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
            check(dc->CreateBitmap(D2D1::SizeU(width,height),nullptr,0,props,&b));return b;
        };
        auto target=bitmap(D2D1_BITMAP_OPTIONS_TARGET);
        auto copy=bitmap(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW);
        auto draw=[&](bool original,bool paper=false,int region=0){
            dc->SetTarget(target.Get());dc->BeginDraw();dc->Clear(D2D1::ColorF(0,0.f));
            painter.BeginFrame(dc.Get(),scale);
            const float x=128.25f,y=127.625f;
            const float dy=blur==3.f?1.f:10.f;
            const lg::Rect page{x/scale,y/scale-dy,421,595};
            lg::Rect viewport{0,0,width/scale,height/scale};
            if(region==1)viewport={0,page.y+200,viewport.w,140};
            if(region==2)viewport={page.x+151,page.y+200,100,140};
            if(region)painter.PushClip(viewport,false);
            const auto aa=dc->GetAntialiasMode();
            if(original){
                dc->SetTransform(D2D1::Matrix3x2F::Identity());
                const float left=x+(421*scale-w)/2,top=y+(595*scale-h)/2;
                dc->DrawBitmap(e->bitmap.Get(),D2D1::RectF(left-e->pad,top-e->pad,left+w+e->pad,top+h+e->pad),1.f,D2D1_INTERPOLATION_MODE_LINEAR);
                dc->SetTransform(D2D1::Matrix3x2F::Scale(scale,scale));
            }else if(paper)lg::DrawPaperShadow(painter,page,viewport,2.f,dy,blur,color);
            else lg::DrawBoxShadow(painter,{x/scale,y/scale,421,595},2.f,0.f,blur,color);
            if(aa!=dc->GetAntialiasMode())throw std::runtime_error("AA state changed");
            if(paper)painter.FillRect(page,lg::Color{1,1,1,1});
            if(region)painter.PopClip();
            if(!painter.EndFrame())throw std::runtime_error("unbalanced frame");
            check(dc->EndDraw());dc->SetTarget(nullptr);
            check(copy->CopyFromBitmap(nullptr,target.Get(),nullptr));D2D1_MAPPED_RECT data{};
            check(copy->Map(D2D1_MAP_OPTIONS_READ,&data));std::vector<unsigned char> pixels;
            for(int row=0;row<height;++row){const auto p=data.bits+data.pitch*row;pixels.insert(pixels.end(),p,p+width*4);}
            check(copy->Unmap());return pixels;
        };
        auto a=draw(true),b=draw(false);unsigned delta=0,changed=0;
        for(size_t i=0;i<a.size();++i){const unsigned d=std::abs(int(a[i])-int(b[i]));delta=std::max(delta,d);changed+=d>2;
            if(d>2&&changed<=3)printf("pixel x=%zu y=%zu channel=%zu expected=%d actual=%d\n",i/4%width,i/4/width,i%4,a[i],b[i]);}
        if(a[4*((height/2)*width+width/2)+3]<90)return 4;
        printf("scale=%.2f blur=%.0f maxDelta=%u channelsOver2=%u\n",scale,blur,delta,changed);
        worst=std::max(worst,delta);
        const auto paperRef=draw(true,true),paper=draw(false,true),reused=draw(false,true);
        unsigned paperDelta=0;
        for(size_t i=0;i<paper.size();++i)paperDelta=std::max(paperDelta,unsigned(std::abs(int(paper[i])-int(paperRef[i]))));
        if(paper!=reused)throw std::runtime_error("unstable repeated page");
        printf("paper maxDelta=%u\n",paperDelta);
        worst=std::max(worst,paperDelta);
        for(int region:{1,2}){
            const auto before=lg::Cache().paperCalls;
            const auto ref=draw(true,true,region),clipped=draw(false,true,region);
            if(lg::Cache().paperCalls-before!=(region==1?2u:0u))return 17;
            for(size_t i=0;i<ref.size();++i)worst=std::max(worst,unsigned(std::abs(int(ref[i])-int(clipped[i]))));
        }
    }
    printf("paper patches=%llu calls=%llu\n",lg::Cache().paperPatches,lg::Cache().paperCalls);
    if(lg::Cache().paperPatches!=48||lg::Cache().paperCalls!=216)return 16;
    printf("all clipped/full comparisons: worst=%u\n",worst);
    lg::ShadowCache stress;
    if(!lg::Ensure(stress,dc.Get()))return 5;
    for(int i=0;i<120;++i){
        if(!lg::Shadow(stress,480+i,450,2,3,{0,0,0,.3f}))return 6;
        uint64_t used=0;for(const auto& kv:stress.entries)used+=kv.second.bytes;
        if(used!=stress.retained||used>lg::ShadowCache::budget||stress.entries.size()>96)return 7;
    }
    printf("120 insertions: bytes=%llu entries=%zu\n",static_cast<unsigned long long>(stress.retained),stress.entries.size());
    stress.Reset(nullptr);if(stress.retained||!stress.entries.empty())return 8;
    if(!lg::Ensure(stress,dc.Get()))return 15;
    for(int i=0;i<110;++i){
        if(!lg::Shadow(stress,30+i,32,2,3,{0,0,0,.3f}))return 11;
    }
    if(stress.entries.size()!=96)return 12;
    const auto used=stress.retained;
    if(!lg::Shadow(stress,139,32,2,3,{0,0,0,.3f})||stress.retained!=used)return 13;
    if(lg::Shadow(stress,5000,5000,2,3,{0,0,0,.3f})||stress.retained!=used)return 14;
    puts("PASS: entry cap, cache hit and oversize guard");
    return worst>2?9:0;
}catch(const std::exception& e){puts(e.what());return 10;}
