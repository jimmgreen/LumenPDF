#include <d3d11.h>
#include <vector>
#include <stdexcept>
#include <lg/GlassHost.h>
#include <lg/GlassPaint.h>
#include <d2d1_3.h>
#include <wrl/client.h>
#include <cstdio>
struct Surface : lg::GlassHost { using lg::GlassHost::Draw; using lg::GlassHost::Arrange; using lg::GlassHost::DrawOverlay; };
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
    auto render=[&](Surface& surface,lg::Control& owner,int mode,bool partial=false,
                    lg::Color neighbor={0,0,0,0},float gap=8.f){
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
        // Paint the tinted button last so its neighbor needs the previous frame's color.
        if(neighbor.a>0){
            glass.shape={{210+gap,30,140,60},15};
            glass.material=lg::Material::Tinted(neighbor);
            glass.material.shadow=0; // Changing the gap must not move a shadow across the sample area.
            if(!lg::PaintGlass(painter,owner,glass))throw std::runtime_error("neighbor draw failed");
        }
        surface.DrawOverlay(painter,lg::Theme{});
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
    for(int mode:{0,1}){
        Surface pair;auto& owner=pair.Add<lg::StackPanel>();
        auto settled=[&](lg::Color color,float gap){
            render(pair,owner,mode,false,color,gap);
            auto result=render(pair,owner,mode,false,color,gap);
            if(result!=render(pair,owner,mode,false,color,gap))throw std::runtime_error("spill accumulated on repaint");
            return result;
        };
        const auto red=settled({1,0,0,1},8),blue=settled({0,0,1,1},8);
        const auto distant=settled({0,0,1,1},32),gray=settled({.5f,.5f,.5f,1},32);
        const auto neutral=settled({.5f,.5f,.5f,1},8),none=settled({0,0,0,0},8);
        int changed=0;
        for(int y=30;y<90;++y)for(int x=30;x<210;++x){
            const int i=(y*w+x)*4;
            for(int c=0;c<3;++c){
                if(distant[i+c]!=gray[i+c])throw std::runtime_error("distant button cast a color");
                if(neutral[i+c]!=none[i+c])throw std::runtime_error("gray button cast a color");
                if(x<140&&red[i+c]!=blue[i+c])throw std::runtime_error("wrong edge changed");
            }
            if(red[i+2]>blue[i+2]+8&&blue[i]>red[i]+8)++changed;
        }
        if(changed<20)throw std::runtime_error("neighbor color missing from glass edge");
        printf("PASS neighbor spill mode=%d, %d pixels followed red/blue, stable repaint\n",mode,changed);
    }
    return 0;
}catch(const std::exception& e){puts(e.what());return 1;}
