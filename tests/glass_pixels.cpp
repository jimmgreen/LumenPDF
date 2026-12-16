#include <d3d11.h>
#include <vector>
#include <stdexcept>
#include <lg/GlassHost.h>
#include <lg/GlassPaint.h>
#include <d2d1_3.h>
#include <wrl/client.h>
#include <cstdio>
struct Surface : lg::GlassHost { using lg::GlassHost::Draw; using lg::GlassHost::Arrange; };
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr){if(FAILED(hr))throw std::runtime_error("D2D operation failed");}
int main()try{
    check(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED));
    struct ComLifetime{~ComLifetime(){CoUninitialize();}} com;
    setvbuf(stdout,nullptr,_IONBF,0);
    ComPtr<ID3D11Device> d3d;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
          nullptr,0,D3D11_SDK_VERSION,&d3d,nullptr,nullptr));
    ComPtr<IDXGIDevice> dxgi;check(d3d.As(&dxgi));
    ComPtr<ID2D1Device> device;check(D2D1CreateDevice(dxgi.Get(),nullptr,&device));
    ComPtr<ID2D1DeviceContext> context;check(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&context));
    ComPtr<ID2D1DeviceContext2> dc;check(context.As(&dc));
    dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    lg::Painter painter;
    constexpr unsigned w=480,h=320;
    auto bitmap=[&](D2D1_BITMAP_OPTIONS flags){
        ComPtr<ID2D1Bitmap1> b;
        auto props=D2D1::BitmapProperties1(flags,D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        check(dc->CreateBitmap(D2D1::SizeU(w,h),nullptr,0,props,&b));return b;
    };
    auto target=bitmap(D2D1_BITMAP_OPTIONS_TARGET);
    auto copy=bitmap(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW);
    auto render=[&](Surface& surface,lg::Control& owner,int mode,bool partial=false){
        const float scale=mode==3?1.5f:1.f;
        auto shader=lg::SaplingsBackdrop(mode==1);
        if(mode==2){shader.time+=.25f;shader.center={.17f,.63f};}
        if(mode==4)surface.BackdropColor({.7f,.1f,.2f,1.f});
        else if(mode>=5&&mode<=7){
            if(mode!=6&&!partial)surface.BackdropImage(mode==7?L"app/backgrounds/mountains.jpg":L"app/backgrounds/dunes.jpg");
            surface.BackdropVeil({.1f,.1f,.3f,mode==6?.4f:0.f});
        }else surface.BackdropShader(shader);
        surface.Arrange(mode==9?lg::Rect{0,0,2800,1600}:lg::Rect{0,0,(mode==8?w-30:w)/scale,h/scale});
        dc->SetTarget(target.Get());dc->BeginDraw();
        painter.BeginFrame(dc.Get(),scale);
        if(partial)painter.PushClip({105/scale,0,(w-105)/scale,h/scale},false);
        dc->Clear(D2D1::ColorF(0,0.f));
        surface.Draw(painter,lg::Theme{});
        lg::GlassPaint glass{};glass.shape={{30,30,180,60},15};glass.material=surface.DefaultMaterial();
        if(!lg::PaintGlass(painter,owner,glass))throw std::runtime_error("glass draw failed");
        if(surface.BackdropImageFailed())throw std::runtime_error("image load failed");
        if(partial)painter.PopClip();
        if(!painter.EndFrame())throw std::runtime_error("unbalanced frame");
        check(dc->EndDraw());dc->SetTarget(nullptr);
        check(copy->CopyFromBitmap(nullptr,target.Get(),nullptr));D2D1_MAPPED_RECT data{};
        check(copy->Map(D2D1_MAP_OPTIONS_READ,&data));std::vector<unsigned char> pixels;
        for(unsigned row=0;row<h;++row){const auto p=data.bits+data.pitch*row;pixels.insert(pixels.end(),p,p+w*4);}
        check(copy->Unmap());return pixels;
    };
    Surface existing;auto& child=existing.Add<lg::StackPanel>();
    std::vector<unsigned char> last;
    for(int mode:{0,1,2,3,4,5,6,7,8,9,0}){
        Surface fresh;auto& owner=fresh.Add<lg::StackPanel>();
        // Image edges composite over the host palette. Match the configured base in both hosts.
        if(mode>=4&&mode<=7)fresh.BackdropShader(lg::SaplingsBackdrop(false));
        if(mode==6)fresh.BackdropImage(L"app/backgrounds/dunes.jpg");
        auto expected=render(fresh,owner,mode),actual=render(existing,child,mode),hit=render(existing,child,mode);
        const auto clipped=render(existing,child,mode,true);
        if(clipped!=hit){printf("FAIL partial update state %d\n",mode);return 3;}
        if(expected!=actual||actual!=hit||actual==last){
            int errors=0,worst=0;size_t where=0;
            for(size_t i=0;i<actual.size();++i){int d=std::abs(int(actual[i])-int(expected[i]));if(d)++errors;if(d>worst){worst=d;where=i;}}
            printf("FAIL mode=%d fresh=%d repeat=%d unchanged=%d changed=%d worst=%d at %zu,%zu\n",mode,expected==actual,actual==hit,actual==last,errors,worst,where/4%w,where/4/w);return 2;
        }
        printf("state %d matches\n",mode);last=std::move(actual);
    }
    puts("PASS 11 glass states: fresh, changed, repeated and partially repainted pixels exact");
    return 0;
}catch(const std::exception& e){puts(e.what());return 1;}
