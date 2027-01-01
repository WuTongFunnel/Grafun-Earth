#pragma once
#include <windows.h>
#include <cstdint>
#include <vector>
#include <cstring>
#include <string>
#include <oleacc.h>
#include <dwmapi.h>
#pragma comment(lib,"dwmapi.lib")
#include <functional>

class WallpaperHost {
    HWND window_=nullptr,host_=nullptr,progman_=nullptr,icons_=nullptr,layer_=nullptr;
    RECT screen_{};
    HDC dc_=nullptr;
    HBITMAP bitmap_=nullptr,oldBitmap_=nullptr;
    void* pixels_=nullptr;
    bool exit_=false,hotkey_=false,raw_=false,dragging_=false,probe_=false,toggleUI_=false,uiHotkey_=false;
    std::string error_;
    bool fail(const char* stage){error_=std::string(stage)+" (Win32 "+std::to_string(GetLastError())+")";return false;}
    bool failCleanup(const char* stage){fail(stage);leave();return false;}
    POINT last_{};
    int wheel_=0;
    HHOOK mouseHook_=nullptr;bool leftOwned_=false;
    inline static WallpaperHost* inputOwner_=nullptr;
    static constexpr int hotkeyId=0x4745,uiHotkeyId=0x4746;
    static constexpr wchar_t windowClass[]=L"GrafunEarthWallpaperSurface";

    static bool usable(HWND w,const RECT& monitor){
        if(!w||!IsWindowVisible(w)||FindWindowExW(w,nullptr,L"SHELLDLL_DefView",nullptr))return false;
        RECT r{},overlap{};if(!GetWindowRect(w,&r)||!IntersectRect(&overlap,&r,&monitor))return false;
        return overlap.right-overlap.left>=monitor.right-monitor.left-2 &&
               overlap.bottom-overlap.top>=monitor.bottom-monitor.top-2;
    }
    struct Search {RECT monitor; HWND host=nullptr,icons=nullptr;};
    static BOOL CALLBACK findClassic(HWND root,LPARAM value){
        auto& s=*reinterpret_cast<Search*>(value);
        HWND icons=FindWindowExW(root,nullptr,L"SHELLDLL_DefView",nullptr);
        if(!icons)return TRUE;
        for(HWND w=FindWindowExW(nullptr,root,L"WorkerW",nullptr);w;w=FindWindowExW(nullptr,w,L"WorkerW",nullptr))
            if(usable(w,s.monitor)){s.host=w;s.icons=icons;return FALSE;}
        return TRUE;
    }
    bool locate(){
        // Raised desktop (Windows 11): put our own layered window BETWEEN
        // the icon view and the wallpaper layer, as siblings under Progman.
        HWND icons=FindWindowExW(progman_,nullptr,L"SHELLDLL_DefView",nullptr);
        if(icons){
            for(HWND w=FindWindowExW(progman_,nullptr,L"WorkerW",nullptr);w;w=FindWindowExW(progman_,w,L"WorkerW",nullptr))
                if(usable(w,screen_)){host_=progman_;icons_=icons;layer_=w;return true;}
        }
        Search search{screen_};EnumWindows(findClassic,reinterpret_cast<LPARAM>(&search));
        if(search.host){host_=search.host;icons_=search.icons;layer_=nullptr;return true;}
        return false;
    }
    bool onDesktop(POINT p)const {
        if(!window_||!PtInRect(&screen_,p))return false;
        HWND iconRoot=GetAncestor(icons_,GA_ROOT);
        HWND hit=WindowFromPoint(p),root=GetAncestor(hit,GA_ROOT);
        return root&&(root==progman_||root==host_||root==iconRoot);
    }
    bool emptyDesktop(POINT p)const {
        const HWND list=FindWindowExW(icons_,nullptr,L"SysListView32",nullptr);
        if(!list||!IsWindowVisible(list))return true;
        // Ask Explorer's accessibility provider for the role at this point.
        // Never read icon names, and leave unknown/icon targets to Explorer.
        IAccessible* item=nullptr;VARIANT child{},role{};VariantInit(&child);VariantInit(&role);
        const HRESULT hr=AccessibleObjectFromPoint(p,&item,&child);
        bool blank=false;
        if(SUCCEEDED(hr)&&item){
            if(SUCCEEDED(item->get_accRole(child,&role))&&role.vt==VT_I4){
                const long r=role.lVal;
                blank=(r==ROLE_SYSTEM_LIST||r==ROLE_SYSTEM_CLIENT||r==ROLE_SYSTEM_PANE||r==ROLE_SYSTEM_WINDOW);
            }
            item->Release();
        }
        VariantClear(&role);VariantClear(&child);return blank;
    }
    static LRESULT CALLBACK mouseHook(int code,WPARAM wp,LPARAM lp){
        auto self=inputOwner_;
        if(code==HC_ACTION&&self&&self->active()){
            auto p=reinterpret_cast<const MSLLHOOKSTRUCT*>(lp)->pt;
            // Only intercept a click that starts on the actual desktop
            // background; other apps, icons and right clicks pass through.
            if(wp==WM_LBUTTONDOWN&&self->onDesktop(p)&&self->emptyDesktop(p)){
                self->leftOwned_=true;self->dragging_=false;self->last_=p;return 1;
            }
            if(wp==WM_LBUTTONUP&&self->leftOwned_){
                self->leftOwned_=false;self->dragging_=false;return 1;
            }
        }
        return CallNextHookEx(nullptr,code,wp,lp);
    }
    static LRESULT CALLBACK wndProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<WallpaperHost*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(msg==WM_NCCREATE){self=static_cast<WallpaperHost*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
        if(self){
            if(msg==WM_HOTKEY&&wp==hotkeyId){self->exit_=true;return 0;}
            if(msg==WM_HOTKEY&&wp==uiHotkeyId){self->toggleUI_=true;return 0;}
            if(msg==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
            if(msg==WM_ERASEBKGND)return 1;
            if(msg==WM_PAINT&&self->layer_){PAINTSTRUCT ps{};HDC target=BeginPaint(h,&ps);if(target&&self->dc_)BitBlt(target,0,0,self->width(),self->height(),self->dc_,0,0,SRCCOPY);EndPaint(h,&ps);return 0;}
            if(msg==WM_CLOSE){self->exit_=true;return 0;}
            if(msg==WM_INPUT){
                POINT p{};GetCursorPos(&p);
                if(self->onDesktop(p)){
                    RAWINPUT ri{};UINT bytes=sizeof(ri);
                    if(GetRawInputData(reinterpret_cast<HRAWINPUT>(lp),RID_INPUT,&ri,&bytes,sizeof(RAWINPUTHEADER))!=UINT(-1)&&ri.header.dwType==RIM_TYPEMOUSE)
                        if(ri.data.mouse.usButtonFlags&RI_MOUSE_WHEEL)self->wheel_+=static_cast<SHORT>(ri.data.mouse.usButtonData);
                }
            }
        }
        return DefWindowProcW(h,msg,wp,lp);
    }
    static bool registerClass(){
        WNDCLASSEXW c{};c.cbSize=sizeof(c);c.lpfnWndProc=wndProc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=windowClass;
        return RegisterClassExW(&c)!=0||GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
    }
    static BITMAPINFO info(int width,int height){
        BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=width;bi.bmiHeader.biHeight=-height;
        bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;return bi;
    }
public:
    struct Input {bool dragging=false;POINT before{},after{},pointer{};int wheel=0;};
    WallpaperHost()=default;
    WallpaperHost(const WallpaperHost&)=delete;
    ~WallpaperHost(){leave();}
    bool active()const{return window_!=nullptr;}
    bool alive()const{return window_&&IsWindow(window_)&&IsWindow(host_)&&GetParent(window_)==host_;}
    bool exitRequested(){const bool e=exit_;exit_=false;return e;}
    bool uiRequested(){const bool e=toggleUI_;toggleUI_=false;return e;}
    const std::string& error()const{return error_;}
    RECT screen()const{return screen_;}
    int width()const{return screen_.right-screen_.left;}
    int height()const{return screen_.bottom-screen_.top;}
    // Conservatively subtract opaque windows above the target.
    static bool coveredByOpaqueWindows(const RECT& area,HWND target){
        if(!target||area.right<=area.left||area.bottom<=area.top)return false;
        HRGN remaining=CreateRectRgnIndirect(&area), cover=CreateRectRgn(0,0,0,0);
        if(!remaining||!cover){if(remaining)DeleteObject(remaining);if(cover)DeleteObject(cover);return false;}
        bool covered=false;unsigned count=0;
        for(HWND h=GetTopWindow(nullptr);h&&h!=target&&count++<4096;h=GetWindow(h,GW_HWNDNEXT)){
            if(!IsWindowVisible(h)||IsIconic(h))continue;
            if(GetWindowLongPtrW(h,GWL_EXSTYLE)&(WS_EX_LAYERED|WS_EX_TRANSPARENT))continue;
            DWORD cloaked=0;
            if(FAILED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloaked,sizeof(cloaked)))||cloaked)continue;
            wchar_t cls[64]{};GetClassNameW(h,cls,64);
            if(wcscmp(cls,L"Progman")==0||wcscmp(cls,L"WorkerW")==0)continue;
            RECT rect{};
            if(FAILED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&rect,sizeof(rect)))&&!GetWindowRect(h,&rect))continue;
            RECT overlap{};if(!IntersectRect(&overlap,&rect,&area))continue;
            SetRectRgn(cover,overlap.left,overlap.top,overlap.right,overlap.bottom);
            if(CombineRgn(remaining,remaining,cover,RGN_DIFF)==NULLREGION){covered=true;break;}
        }
        DeleteObject(cover);DeleteObject(remaining);return covered;
    }
    bool covered()const{
        if(!alive())return false;
        RECT area=screen_;
        POINT center{(area.left+area.right)/2,(area.top+area.bottom)/2};
        MONITORINFO mi{sizeof(MONITORINFO)};
        if(GetMonitorInfoW(MonitorFromPoint(center,MONITOR_DEFAULTTONEAREST),&mi))area=mi.rcWork;
        return coveredByOpaqueWindows(area,GetAncestor(host_,GA_ROOT));
    }
    static bool controllerCovered(HWND h){
        RECT area{};if(!IsWindowVisible(h)||IsIconic(h)||!GetWindowRect(h,&area))return true;
        DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&area,sizeof(area));
        return coveredByOpaqueWindows(area,h);
    }
    bool enter(HWND controller,bool probe=false){
        probe_=probe;error_.clear();
        if(active()||!IsWindow(controller))return fail("controller HWND");
        MONITORINFO mi{sizeof(MONITORINFO)};
        if(!GetMonitorInfoW(MonitorFromWindow(controller,MONITOR_DEFAULTTONEAREST),&mi))return fail("monitor geometry");
        screen_=mi.rcMonitor;progman_=FindWindowW(L"Progman",nullptr);
        if(!progman_)return fail("Progman not found");if(!registerClass())return fail("wallpaper window class");
        // On Windows 11 >=26100 the raised hierarchy can already exist while
        // DefView still draws an opaque copy of the original wallpaper.
        // Explicitly request the raised/transparent desktop on every entry,
        // even when a WorkerW child was already found.
        if(!probe_){DWORD_PTR ignored=0;SendMessageTimeoutW(progman_,0x052C,0xD,1,SMTO_ABORTIFHUNG,1000,&ignored);}
        if(!locate()){
            if(probe_)return fail("desktop layer geometry");
            DWORD_PTR ignored=0;
            SendMessageTimeoutW(progman_,0x052C,0xD,1,SMTO_ABORTIFHUNG,1000,&ignored);
            SendMessageTimeoutW(progman_,0x052C,0xD,0,SMTO_ABORTIFHUNG,1000,&ignored);
            if(!locate()){SendMessageTimeoutW(progman_,0x052C,0,0,SMTO_ABORTIFHUNG,1000,&ignored);if(!locate())return fail("desktop layer geometry");}
        }
        POINT p{screen_.left,screen_.top};MapWindowPoints(HWND_DESKTOP,host_,&p,1);
        // Independent Win32 layered surface, no CS_OWNDC, no reparenting of
        // GLFW/Vulkan or controller. A DIB transports the SDR output to DWM.
        window_=CreateWindowExW(WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT,
            windowClass,L"Grafun Earth desktop",WS_CHILD|WS_CLIPSIBLINGS,p.x,p.y,width(),height(),
            host_,nullptr,GetModuleHandleW(nullptr),this);
        if(!window_)return fail("CreateWindowEx layered child");
        // Modern Explorer uses an opaque layered child with redirected paint,
        // rather than a per-pixel UpdateLayeredWindow surface.
        if(layer_&&!SetLayeredWindowAttributes(window_,0,255,LWA_ALPHA))return failCleanup("SetLayeredWindowAttributes");
        if(!probe_){
            // A shortcut conflict must not prevent entering wallpaper mode.
            // The independent controller and taskbar always remain available.
            hotkey_=RegisterHotKey(window_,hotkeyId,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,VK_F11)!=FALSE;
            uiHotkey_=RegisterHotKey(window_,uiHotkeyId,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,'U')!=FALSE;
            RAWINPUTDEVICE mouse{1,2,RIDEV_INPUTSINK,window_};raw_=RegisterRawInputDevices(&mouse,1,sizeof(mouse))!=FALSE;
        }
        dc_=CreateCompatibleDC(nullptr);auto bi=info(width(),height());
        bitmap_=CreateDIBSection(dc_,&bi,DIB_RGB_COLORS,&pixels_,nullptr,0);
        if(!dc_||!bitmap_||!pixels_)return failCleanup("create desktop DIB");
        oldBitmap_=static_cast<HBITMAP>(SelectObject(dc_,bitmap_));
        if(!SetWindowPos(window_,layer_?icons_:HWND_BOTTOM,p.x,p.y,width(),height(),SWP_NOACTIVATE|SWP_FRAMECHANGED)){
            return failCleanup("position layered window below icons");
        }
        dragging_=false;wheel_=0;exit_=false;leftOwned_=false;
        if(!probe_){inputOwner_=this;mouseHook_=SetWindowsHookExW(WH_MOUSE_LL,mouseHook,GetModuleHandleW(nullptr),0);if(!mouseHook_)inputOwner_=nullptr;}
        return true;
    }
    bool present(const uint32_t* bgra,int w,int h,const std::function<void(HDC,int,int)>& overlay={}){
        if(!alive()||!bgra||w<1||h<1)return fail("wallpaper window no longer attached");
        if(w==width()&&h==height())std::memcpy(pixels_,bgra,size_t(w)*h*4);
        else {auto bi=info(w,h);SetStretchBltMode(dc_,COLORONCOLOR);if(StretchDIBits(dc_,0,0,width(),height(),0,0,w,h,bgra,&bi,DIB_RGB_COLORS,SRCCOPY)==GDI_ERROR)return fail("stretch image");}
        if(overlay)overlay(dc_,width(),height());
        if(!layer_){
            SIZE size{width(),height()};POINT origin{};BLENDFUNCTION blend{AC_SRC_OVER,0,255,0};
            if(!UpdateLayeredWindow(window_,nullptr,nullptr,&size,dc_,&origin,0,&blend,ULW_ALPHA))return fail("UpdateLayeredWindow");
        }
        if(!probe_&&!IsWindowVisible(window_)){
            ShowWindow(window_,SW_SHOWNOACTIVATE);
            if(!SetWindowPos(window_,layer_?icons_:HWND_BOTTOM,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW))return fail("show wallpaper under icons");
        }
        if(layer_){
            // Copy the SDR DIB into the redirected Win32 surface. The shell
            // icon view remains independently composited above it.
            HDC target=GetDC(window_);if(!target)return fail("wallpaper redirected DC");
            BOOL ok=BitBlt(target,0,0,width(),height(),dc_,0,0,SRCCOPY);ReleaseDC(window_,target);
            if(!ok)return fail("wallpaper BitBlt");
        }
        return true;
    }
    size_t countDifferentPixels(uint32_t initial)const{
        if(!pixels_)return 0;size_t changed=0;auto p=static_cast<const uint32_t*>(pixels_);
        for(size_t i=0;i<size_t(width())*height();++i)if((p[i]&0xffffffu)!=(initial&0xffffffu))++changed;
        return changed;
    }
    Input input(){
        Input in{};POINT p{};GetCursorPos(&p);
        if(!onDesktop(p)){dragging_=false;wheel_=0;return in;}
        const HWND list=FindWindowExW(icons_,nullptr,L"SysListView32",nullptr);
        // Middle drag never selects/moves desktop icons. Left drag is also
        // enabled when Explorer's icon list is hidden.
        const bool down=leftOwned_||(GetAsyncKeyState(VK_MBUTTON)&0x8000)!=0||
            (!mouseHook_&&(!list||!IsWindowVisible(list))&&(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0);
        if(down&&dragging_){in.dragging=true;in.before={last_.x-screen_.left,last_.y-screen_.top};in.after={p.x-screen_.left,p.y-screen_.top};}
        dragging_=down;last_=p;in.pointer={p.x-screen_.left,p.y-screen_.top};in.wheel=wheel_;wheel_=0;return in;
    }
    void leave(){
        if(mouseHook_){UnhookWindowsHookEx(mouseHook_);mouseHook_=nullptr;}if(inputOwner_==this)inputOwner_=nullptr;leftOwned_=false;
        if(raw_){RAWINPUTDEVICE mouse{1,2,RIDEV_REMOVE,nullptr};RegisterRawInputDevices(&mouse,1,sizeof(mouse));raw_=false;}
        if(hotkey_&&IsWindow(window_))UnregisterHotKey(window_,hotkeyId);
        if(uiHotkey_&&IsWindow(window_))UnregisterHotKey(window_,uiHotkeyId);uiHotkey_=false;
        hotkey_=false;
        if(IsWindow(window_))DestroyWindow(window_);
        if(dc_&&oldBitmap_)SelectObject(dc_,oldBitmap_);
        if(bitmap_)DeleteObject(bitmap_);
        if(dc_)DeleteDC(dc_);
        window_=host_=progman_=icons_=layer_=nullptr;dc_=nullptr;bitmap_=oldBitmap_=nullptr;pixels_=nullptr;dragging_=exit_=false;wheel_=0;
    }
};
