#pragma once
// The same assertions run against each platform's production ImGui renderer.
#include "imgui.h"
#include <cstdio>
#include <algorithm>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
#else
#include <SDL.h>
#include <SDL_opengl.h>
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"
#endif

class TestRenderer
{
    int width=0, height=0;
#ifdef _WIN32
    HWND window=nullptr;
    ID3D11Device* device=nullptr;
    ID3D11DeviceContext* context=nullptr;
    IDXGISwapChain* swap=nullptr;
    ID3D11RenderTargetView* target=nullptr;
    static LRESULT CALLBACK Proc(HWND w,UINT m,WPARAM p,LPARAM l)
    {
        if(ImGui_ImplWin32_WndProcHandler(w,m,p,l)) return 1;
        return DefWindowProcW(w,m,p,l);
    }
#else
    SDL_Window* window=nullptr;
    SDL_GLContext gl=nullptr;
#endif
public:
    bool Create(int w,int h)
    {
        width=w;height=h;
#ifdef _WIN32
        WNDCLASSW wc{};wc.lpfnWndProc=Proc;wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpszClassName=L"SharedPersianTest";RegisterClassW(&wc);
        window=CreateWindowW(wc.lpszClassName,L"Shared Persian verification",WS_OVERLAPPEDWINDOW,
                            0,0,w,h,nullptr,nullptr,wc.hInstance,nullptr);
        if(!window) return false;
        DXGI_SWAP_CHAIN_DESC desc{};desc.BufferCount=2;desc.BufferDesc.Width=w;desc.BufferDesc.Height=h;
        desc.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.OutputWindow=window;desc.SampleDesc.Count=1;desc.Windowed=TRUE;
        auto hr=D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,
            D3D11_SDK_VERSION,&desc,&swap,&device,nullptr,&context);
        if(FAILED(hr)) hr=D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
            D3D11_SDK_VERSION,&desc,&swap,&device,nullptr,&context);
        if(FAILED(hr))return false;
        ID3D11Texture2D* back=nullptr;
        if(FAILED(swap->GetBuffer(0,IID_PPV_ARGS(&back))))return false;
        hr=device->CreateRenderTargetView(back,nullptr,&target);back->Release();
        return SUCCEEDED(hr);
#else
        if(SDL_Init(SDL_INIT_VIDEO)!=0)return false;
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
        window=SDL_CreateWindow("Persian verification",0,0,w,h,SDL_WINDOW_OPENGL|SDL_WINDOW_HIDDEN);
        gl=window?SDL_GL_CreateContext(window):nullptr;return gl!=nullptr;
#endif
    }
    void Init()
    {
#ifdef _WIN32
        ImGui_ImplWin32_Init(window);ImGui_ImplDX11_Init(device,context);
#else
        ImGui_ImplSDL2_InitForOpenGL(window,gl);ImGui_ImplOpenGL3_Init("#version 330 core");
#endif
    }
    void NewFrame(bool platform=true)
    {
#ifdef _WIN32
        ImGui_ImplDX11_NewFrame();if(platform)ImGui_ImplWin32_NewFrame();
#else
        ImGui_ImplOpenGL3_NewFrame();if(platform)ImGui_ImplSDL2_NewFrame();
#endif
        ImGui::GetIO().DisplaySize=ImVec2((float)width,(float)height);
        ImGui::GetIO().DeltaTime=1.0f/60;
    }
    void Render()
    {
#ifdef _WIN32
        const float clear[]={.08f,.09f,.12f,1};
        context->OMSetRenderTargets(1,&target,nullptr);context->ClearRenderTargetView(target,clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());context->Flush();
#else
        glViewport(0,0,width,height);glClearColor(.08f,.09f,.12f,1);glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());glFinish();
#endif
    }
    bool Healthy()
    {
#ifdef _WIN32
        return device->GetDeviceRemovedReason()==S_OK;
#else
        return glGetError()==GL_NO_ERROR;
#endif
    }
    bool Save(const char* path)
    {
        std::vector<unsigned char> pixels(width*height*3);
#ifdef _WIN32
        ID3D11Texture2D* back=nullptr;
        if(FAILED(swap->GetBuffer(0,IID_PPV_ARGS(&back))))return false;
        D3D11_TEXTURE2D_DESC desc{};back->GetDesc(&desc);desc.Usage=D3D11_USAGE_STAGING;
        desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.MiscFlags=0;
        ID3D11Texture2D* copy=nullptr;
        auto hr=device->CreateTexture2D(&desc,nullptr,&copy);
        if(FAILED(hr)){back->Release();return false;}
        context->CopyResource(copy,back);back->Release();D3D11_MAPPED_SUBRESOURCE mapped{};
        hr=context->Map(copy,0,D3D11_MAP_READ,0,&mapped);
        if(FAILED(hr)){copy->Release();return false;}
        for(int y=0;y<height;y++)for(int x=0;x<width;x++)
            for(int c=0;c<3;c++)pixels[(y*width+x)*3+c]=((unsigned char*)mapped.pData)[y*mapped.RowPitch+x*4+c];
        context->Unmap(copy,0);copy->Release();
#else
        std::vector<unsigned char> bottomUp(pixels.size());
        glReadPixels(0,0,width,height,GL_RGB,GL_UNSIGNED_BYTE,bottomUp.data());
        for(int y=0;y<height;y++)std::copy_n(bottomUp.data()+(height-1-y)*width*3,width*3,pixels.data()+y*width*3);
#endif
        FILE* out=std::fopen(path,"wb");if(!out)return false;
        std::fprintf(out,"P6\n%d %d\n255\n",width,height);
        bool ok=std::fwrite(pixels.data(),1,pixels.size(),out)==pixels.size();
        return std::fclose(out)==0 && ok;
    }
    void ShutdownBackends()
    {
#ifdef _WIN32
        ImGui_ImplDX11_Shutdown();ImGui_ImplWin32_Shutdown();
#else
        ImGui_ImplOpenGL3_Shutdown();ImGui_ImplSDL2_Shutdown();
#endif
    }
    ~TestRenderer()
    {
#ifdef _WIN32
        if(target)target->Release();if(swap)swap->Release();if(context)context->Release();if(device)device->Release();
        if(window)DestroyWindow(window);UnregisterClassW(L"SharedPersianTest",GetModuleHandleW(nullptr));
#else
        if(gl)SDL_GL_DeleteContext(gl);if(window)SDL_DestroyWindow(window);SDL_Quit();
#endif
    }
};
