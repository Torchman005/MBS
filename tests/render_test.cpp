#include "render/renderer.h"

#include <cstdio>
#include <cstdint>
#include <fstream>
#include <vector>

namespace {
int fail(const char* what, HRESULT hr = S_OK) {
    if (hr != S_OK) std::fprintf(stderr, "%s failed: 0x%08lx\n", what, static_cast<unsigned long>(hr));
    else std::fprintf(stderr, "%s failed\n", what);
    return 1;
}
void put16(std::ofstream& f, uint16_t v) { char b[2]={static_cast<char>(v),static_cast<char>(v>>8)};f.write(b,2); }
void put32(std::ofstream& f, uint32_t v) { char b[4]={static_cast<char>(v),static_cast<char>(v>>8),static_cast<char>(v>>16),static_cast<char>(v>>24)};f.write(b,4); }
}
int main() {
    ID3D11Device* device=nullptr; ID3D11DeviceContext* context=nullptr; D3D_FEATURE_LEVEL level;
    HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,&level,&context);
    if(FAILED(hr)) return fail("D3D11CreateDevice",hr);
    D3D11_TEXTURE2D_DESC td={};td.Width=256;td.Height=256;td.MipLevels=1;td.ArraySize=1;td.Format=DXGI_FORMAT_B8G8R8A8_UNORM;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* target=nullptr;hr=device->CreateTexture2D(&td,nullptr,&target);if(FAILED(hr)){context->Release();device->Release();return fail("CreateTexture2D",hr);}
    ID3D11RenderTargetView* rtv=nullptr;hr=device->CreateRenderTargetView(target,nullptr,&rtv);if(FAILED(hr)){target->Release();context->Release();device->Release();return fail("CreateRenderTargetView",hr);}
    petd3d::Renderer* renderer=petd3d::renderer_create(device,context,256);if(!renderer){rtv->Release();target->Release();context->Release();device->Release();return fail("renderer_create");}
    if(!petd3d::renderer_upload_petpack(renderer,"work/fixture.petpack")){petd3d::renderer_destroy(renderer);rtv->Release();target->Release();context->Release();device->Release();return fail("renderer_upload_petpack");}
    const float clear[4]={0,0,0,0};context->ClearRenderTargetView(rtv,clear);
    float identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};float bones[32];for(int b=0;b<2;++b)for(int i=0;i<16;++i)bones[b*16+i]=identity[i];
    petd3d::renderer_draw(renderer,bones,2,rtv,nullptr,256,256,identity,identity);
    D3D11_TEXTURE2D_DESC sd=td;sd.Usage=D3D11_USAGE_STAGING;sd.BindFlags=0;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging=nullptr;hr=device->CreateTexture2D(&sd,nullptr,&staging);if(FAILED(hr)){petd3d::renderer_destroy(renderer);rtv->Release();target->Release();context->Release();device->Release();return fail("Create staging texture",hr);}
    context->CopyResource(staging,target);D3D11_MAPPED_SUBRESOURCE map={};hr=context->Map(staging,0,D3D11_MAP_READ,0,&map);if(FAILED(hr)){staging->Release();petd3d::renderer_destroy(renderer);rtv->Release();target->Release();context->Release();device->Release();return fail("Map staging texture",hr);}
    std::vector<uint8_t> image(256u*256u*4u);bool opaque=false,transparent=false;
    for(unsigned y=0;y<256;++y){const uint8_t* row=static_cast<const uint8_t*>(map.pData)+y*map.RowPitch;for(unsigned x=0;x<256;++x){const uint8_t* px=row+x*4;uint8_t* dst=&image[(y*256+x)*4];dst[0]=px[0];dst[1]=px[1];dst[2]=px[2];dst[3]=px[3];opaque|=px[3]>0;transparent|=px[3]==0;}}
    context->Unmap(staging,0);
    if(!opaque||!transparent){staging->Release();petd3d::renderer_destroy(renderer);rtv->Release();target->Release();context->Release();device->Release();return fail("alpha assertions");}
    std::ofstream bmp("work/render_test.bmp",std::ios::binary);if(!bmp){staging->Release();petd3d::renderer_destroy(renderer);rtv->Release();target->Release();context->Release();device->Release();return fail("open BMP");}
    const uint32_t data_size=256u*256u*4u;bmp.put('B');bmp.put('M');put32(bmp,54+data_size);put16(bmp,0);put16(bmp,0);put32(bmp,54);put32(bmp,40);put32(bmp,256);put32(bmp,256);put16(bmp,1);put16(bmp,32);put32(bmp,0);put32(bmp,data_size);put32(bmp,2835);put32(bmp,2835);put32(bmp,0);put32(bmp,0);
    for(int y=255;y>=0;--y)bmp.write(reinterpret_cast<const char*>(image.data()+static_cast<size_t>(y)*256*4),256*4);bmp.close();if(!bmp){staging->Release();petd3d::renderer_destroy(renderer);rtv->Release();target->Release();context->Release();device->Release();return fail("write BMP");}
    staging->Release();petd3d::renderer_destroy(renderer);rtv->Release();target->Release();context->Release();device->Release();std::puts("[render_test] passed; wrote work/render_test.bmp");return 0;
}
