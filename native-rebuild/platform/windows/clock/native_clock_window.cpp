#include "platform/windows/clock/native_clock_window.h"
#include "platform/windows/widget_ui/widget_corner.h"
#include "platform/windows/clock/clock_window_bounds.h"
#include "platform/windows/clock/clock_renderer.h"
#include "platform/windows/material/acrylic_foreground.h"
#include "platform/windows/widget_ui/StdAfx.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "platform/windows/widget_ui/LumeWidgetColorPicker.h"
#include "platform/windows/widget_ui/LumeWidgetPositionEditor.h"
#include "platform/windows/widget_ui/resource.h"
#include "platform/windows/widget_ui/widget_snap_protocol.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace lume::platform::windows {
namespace {
constexpr wchar_t kClass[]=L"LumeNativeDesktopClock";
constexpr UINT_PTR kRefreshTimer=1;
constexpr UINT_PTR kSnapTimer=2;
constexpr UINT_PTR kDragSnapTimer=3;
constexpr UINT kRefreshDpi=WM_APP+0x471;
// HWND_BOTTOM alone can put the clock behind Explorer's opaque desktop host.
// Insert immediately above that host, below ordinary application windows.
void ShowAtDesktopLevel(HWND window) { desktop_level::Place(window,true); }
HCURSOR ResizeCursor(unsigned edges) {
    using namespace widget_snap;
    if(edges==(Top|Left) || edges==(Bottom|Right)) return LoadCursorW(nullptr,IDC_SIZENWSE);
    if(edges==(Top|Right) || edges==(Bottom|Left)) return LoadCursorW(nullptr,IDC_SIZENESW);
    return LoadCursorW(nullptr,(edges&(Top|Bottom)) ? IDC_SIZENS : IDC_SIZEWE);
}
class MenuGraphics {
public:
    MenuGraphics() { Gdiplus::GdiplusStartupInput input; valid=Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok; }
    ~MenuGraphics() { if(valid) Gdiplus::GdiplusShutdown(token); }
    bool valid=false;
private:
    ULONG_PTR token=0;
};
}

NativeClockWindow::NativeClockWindow(HINSTANCE instance,std::function<void(clock::Action)> handler)
    : instance_(instance),handler_(std::move(handler)) {}
NativeClockWindow::~NativeClockWindow() { *alive_=false; Dispose(); }

bool NativeClockWindow::Configure(clock::Style style,const clock::Appearance& appearance) {
    if (disposed_ || clock::Index(style)>=clock::kStyleCount || !clock::ValidAppearance(appearance)) return false;
    const auto oldAppearance=appearance_;
    const auto oldStyle=style_;
    appearance_=appearance;
    style_=style;
    if(window_&&(appearance_.locked||resize_)){
        dragging_=false;resize_.reset();
        if(GetCapture()==window_)ReleaseCapture();
        ClearSnapGuides();
    }
    if (window_ && !suspended_ && !Paint()) {
        appearance_=oldAppearance; style_=oldStyle;
        return false;
    }
    if (style_!=oldStyle) ArmRefreshTimer();
    return true;
}

void NativeClockWindow::ReloadCustomFonts() {
    if (renderer_) renderer_->ReloadCustomFonts();
    if (window_ && !suspended_) Paint();
}

bool NativeClockWindow::Start() {
    if(disposed_) return false;
    if(window_) { if(suspended_) Resume(); return IsRunning(); }
    renderer_=std::make_unique<ClockRenderer>();
    if(!renderer_->Initialize()) { renderer_.reset(); return false; }
    WNDCLASSEXW cls{};
    cls.cbSize=sizeof(cls); cls.hInstance=instance_; cls.lpfnWndProc=WindowProc;
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW); cls.lpszClassName=kClass;
    if(!RegisterClassExW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) { renderer_.reset(); return false; }
    suspended_=false;
    window_=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,kClass,L"Lume Clock",WS_POPUP,
        appearance_.x,appearance_.y,1,1,nullptr,nullptr,instance_,this);
    if(!window_) { renderer_.reset(); return false; }
    if(!window_layer::Register(window_,window_layer::Kind::Desktop)){Stop();return false;}
    SetPropW(window_,widget_snap::Capability,reinterpret_cast<HANDLE>(1));
    dragSnap_.Bind(window_);
    dpi_=GetDpiForWindow(window_);
    if(!dpi_) dpi_=96;
    if(!Paint()) { Stop(); return false; }
    ShowAtDesktopLevel(window_);
    ArmRefreshTimer();
    return true;
}

void NativeClockWindow::Stop() {
    ClearSnapGuides();
    if(window_) {
        const HWND closing=window_;
        KillTimer(closing,kRefreshTimer);
        KillTimer(closing,kSnapTimer);
        KillTimer(closing,kDragSnapTimer);
        dragging_=false;resize_.reset();
        if(GetCapture()==closing) ReleaseCapture();
        material_.Detach();
        DestroyWindow(closing);
        window_=nullptr;
    }
    renderer_.reset();
    acrylicCanvas_.reset();
    acrylicBackground_ = {};
    snapEdges_=0;snapSource_=nullptr;
    suspended_=false;
}
void NativeClockWindow::ClearSnapGuides() {
    dragSnap_.Clear();snapEdges_=0;snapSource_=nullptr;
    if(window_){KillTimer(window_,kSnapTimer);KillTimer(window_,kDragSnapTimer);}
}
void NativeClockWindow::Suspend() {
    if(!window_ || suspended_) return;
    dragging_=false;resize_.reset();if(GetCapture()==window_)ReleaseCapture();
    ClearSnapGuides();widget_snap::SetEdges(window_,0);
    suspended_=true;
    ForgetAcrylicWindow(window_);
    acrylicCanvas_.reset();
    acrylicBackground_ = {};
    KillTimer(window_,kRefreshTimer);
    window_layer::WantHidden(window_);
    ShowWindow(window_,SW_HIDE);
    material_.Detach();
    renderer_.reset();
}
void NativeClockWindow::Resume() {
    if(!window_ || !suspended_ || disposed_) return;
    renderer_=std::make_unique<ClockRenderer>();
    if(!renderer_->Initialize()) { renderer_.reset(); return; }
    suspended_=false;
    if(!Paint()) { suspended_=true; renderer_.reset(); return; }
    ShowAtDesktopLevel(window_);
    ArmRefreshTimer();
}
void NativeClockWindow::Dispose() { Stop(); disposed_=true; handler_={}; }

POINT NativeClockWindow::Constrain(POINT position,SIZE size) const {
    position.x=std::clamp(position.x,-32768L,32767L);
    position.y=std::clamp(position.y,-32768L,32767L);
    RECT bounds{position.x,position.y,position.x+size.cx,position.y+size.cy};
    // A transparent canvas can cross monitor edges. Only recover positions
    // without a usable grip on any connected display, including negative origins.
    struct Visibility {RECT bounds;SIZE grip;bool reachable=false;};
    Visibility visibility{bounds,ClockGrip(size,dpi_),false};
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR monitor,HDC,LPRECT,LPARAM data)->BOOL {
        auto& view=*reinterpret_cast<Visibility*>(data);
        MONITORINFO info{};info.cbSize=sizeof(info);
        if(GetMonitorInfoW(monitor,&info)&&ClockHasGrip(view.bounds,info.rcWork,view.grip)){
            view.reachable=true;return FALSE;
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&visibility));
    if(visibility.reachable)return position;
    MONITORINFO info{}; info.cbSize=sizeof(info);
    if(GetMonitorInfoW(MonitorFromRect(&bounds,MONITOR_DEFAULTTONEAREST),&info)) {
        position=RecoverClockPosition(position,size,info.rcWork,visibility.grip);
    }
    position.x=std::clamp(position.x,-32768L,32767L);
    position.y=std::clamp(position.y,-32768L,32767L);
    return position;
}

bool NativeClockWindow::Paint() {
    if(!window_ || !renderer_ || suspended_) return false;
    SYSTEMTIME time{}; GetLocalTime(&time);
    ClockBitmap bitmap;
    const auto look=resize_ ? resize_->preview : appearance_;
    const bool acrylic=look.material==clock::kMaterialAcrylic;
    renderer_->SetGlassScope(glassScope_);
    if(!renderer_->Render(style_,look,time,dpi_,bitmap,true)) return false;
    const auto guides=snapEdges_|dragSnap_.Edges();
    widget_snap::DrawBitmapEdges(bitmap.pixels,bitmap.width,bitmap.height,guides,static_cast<unsigned>(std::max(1,MulDiv(2,static_cast<int>(dpi_),96))));
    widget_snap::SetEdges(window_,guides);
    SIZE size{static_cast<LONG>(bitmap.width),static_cast<LONG>(bitmap.height)};
    POINT position=Constrain({look.x-bitmap.originX,look.y-bitmap.originY},size);
    if(resize_) {
        const auto& start=resize_->startBounds;
        position=Constrain({resize_->edges&widget_snap::Left ? start.right-size.cx : start.left,
                            resize_->edges&widget_snap::Top ? start.bottom-size.cy : start.top},size);
    } else if(dragging_) { RECT bounds{}; GetWindowRect(window_,&bounds); position={bounds.left,bounds.top}; }
    if(acrylic) {
        if(!acrylicCanvas_) acrylicCanvas_=std::make_unique<WidgetCanvas>();
        BlendAcrylicBehind(*acrylicCanvas_,acrylicBackground_,bitmap.pixels,bitmap.width,bitmap.height,
            dpi_,window_,glassScope_,bitmap.cornerRadius,&position);
    } else if(acrylicCanvas_) {
        ForgetAcrylicWindow(window_);
        acrylicCanvas_.reset();
        acrylicBackground_ = {};
    }
    BITMAPINFO info{}; info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=size.cx; info.bmiHeader.biHeight=-size.cy;
    info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32; info.bmiHeader.biCompression=BI_RGB;
    HDC screen=GetDC(nullptr);
    HDC memory=CreateCompatibleDC(screen);
    void* pixels=nullptr;
    HBITMAP dib=CreateDIBSection(screen,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    bool success=false;
    if(memory && dib && pixels) {
        std::memcpy(pixels,bitmap.pixels.data(),bitmap.pixels.size()*4);
        const HGDIOBJ previous=SelectObject(memory,dib);
        POINT source{};
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        success=UpdateLayeredWindow(window_,screen,&position,&size,memory,&source,0,&blend,ULW_ALPHA)!=FALSE;
        SelectObject(memory,previous);
    }
    if(dib) DeleteObject(dib);
    if(memory) DeleteDC(memory);
    if(screen) ReleaseDC(nullptr,screen);
    if(success) {
        size_=size;
        contentOffset_={bitmap.originX,bitmap.originY};
        cornerRadius_=bitmap.cornerRadius;
        UpdateMaterial(bitmap.cornerRadius);
    }
    return success;
}

unsigned NativeClockWindow::ResizeEdges(POINT client) const {
    using namespace widget_snap;
    if(appearance_.locked||suspended_||menuOpen_||client.x<0||client.y<0||
       client.x>=size_.cx||client.y>=size_.cy) return 0;
    // Rounded corners must include an opaque part of the layered window.
    const LONG corner=static_cast<LONG>(std::ceil((12.f+cornerRadius_*.3f)*dpi_/96.f));
    const unsigned horizontal=client.x<corner ? Left : client.x>=size_.cx-corner ? Right : 0u;
    const unsigned vertical=client.y<corner ? Top : client.y>=size_.cy-corner ? Bottom : 0u;
    if(horizontal&&vertical) return horizontal|vertical;
    const LONG edge=MulDiv(8,static_cast<int>(dpi_),96);
    if(client.x<edge) return Left;
    if(client.x>=size_.cx-edge) return Right;
    if(client.y<edge) return Top;
    if(client.y>=size_.cy-edge) return Bottom;
    return 0;
}

void NativeClockWindow::PreviewResize(POINT client) {
    if(!ClientToScreen(window_,&client))return;
    auto& gesture=*resize_;
    const auto& start=gesture.startBounds;
    const LONG width=start.right-start.left,height=start.bottom-start.top;
    const LONG dx=client.x-gesture.startCursor.x,dy=client.y-gesture.startCursor.y;
    auto next=appearance_;
    if(clock::IsCard(style_)) {
        const auto edges=gesture.edges;
        const LONG dw=edges&widget_snap::Left ? -dx : edges&widget_snap::Right ? dx : 0;
        const LONG dh=edges&widget_snap::Top ? -dy : edges&widget_snap::Bottom ? dy : 0;
        if(dw||dh) {
            const auto dips=[this](LONG pixels){return MulDiv(pixels,96,static_cast<int>(dpi_));};
            const int startWidth=static_cast<int>(std::lround(clock::CardWidth(next)));
            const int startHeight=static_cast<int>(std::lround(clock::CardHeight(next)));
            next.width=std::clamp(startWidth+dips(dw),clock::kCardMinExtent,clock::kCardMaxExtent);
            next.height=std::clamp(startHeight+dips(dh),clock::kCardMinExtent,clock::kCardMaxExtent);
        }
    } else {
        // The strip scales proportionally from whichever edge the user drags.
        const double w=width,h=height;
        const double outwardX=gesture.edges&widget_snap::Left ? -dx :
            gesture.edges&widget_snap::Right ? dx : 0;
        const double outwardY=gesture.edges&widget_snap::Top ? -dy :
            gesture.edges&widget_snap::Bottom ? dy : 0;
        const double factor=outwardX&&outwardY
            ? 1+(outwardX*w+outwardY*h)/(w*w+h*h)
            : 1+outwardX/w+outwardY/h;
        const int minScale=appearance_.legacySize?50:clock::kMinScalePercent;
        next.scale=std::clamp(static_cast<int>(std::lround(appearance_.scale*factor/10))*10,minScale,300);
    }
    const auto previous=gesture.preview;
    if(next.scale==previous.scale&&next.width==previous.width&&next.height==previous.height)return;
    gesture.preview=next;
    if(!Paint()&&resize_)resize_->preview=previous;
}

void NativeClockWindow::EndResize(bool accept) {
    const auto gesture=std::exchange(resize_,std::nullopt);
    if(!gesture)return;
    if(GetCapture()==window_)ReleaseCapture();
    const auto& look=gesture->preview;
    if(look.scale==appearance_.scale&&look.width==appearance_.width&&look.height==appearance_.height)return;
    if(!accept||!handler_){Paint();return;}
    RECT bounds{};
    if(!GetWindowRect(window_,&bounds)){Paint();return;}
    const int x=static_cast<int>(std::clamp(bounds.left+contentOffset_.x,-32768L,32767L));
    const int y=static_cast<int>(std::clamp(bounds.top+contentOffset_.y,-32768L,32767L));
    if(!clock::IsCard(style_)) {
        clock::Action action{clock::ActionType::ScaleAndPosition,x,y};
        action.scale=look.scale;
        Dispatch(action);
        return;
    }
    Dispatch({clock::ActionType::Bounds,x,y,look.width,look.height});
}

void NativeClockWindow::UpdateMaterial(float cornerRadius) {
    if(appearance_.material==clock::kMaterialNone || appearance_.material==clock::kMaterialAcrylic) {
        if(material_.State()!=WidgetMaterialState::Detached) material_.Detach();
        return;
    }
    // The clock repaints every second; the surface only changes with its shape or kind.
    const bool attached=material_.State()!=WidgetMaterialState::Detached;
    if(attached && attachedMaterial_==appearance_.material && attachedRadius_==cornerRadius &&
       attachedSize_.cx==size_.cx && attachedSize_.cy==size_.cy) return;
    LumeMaterialParameters p{};p.size=sizeof(p);p.owner=window_;
    p.frosted=appearance_.material==clock::kMaterialFrosted;p.opticalProfile=p.frosted ? 1u : 6u;
    p.lightForeground=1;p.studioScope=glassScope_;p.cornerRadius=cornerRadius;
    BOOL animation=TRUE;SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animation,0);p.reducedMotion=!animation;
    p.contactX=-.62f;p.contactY=-.85f;
    if(attached) material_.Update(p); else material_.Attach(p);
    attachedMaterial_=appearance_.material;attachedRadius_=cornerRadius;attachedSize_=size_;
}

void NativeClockWindow::ArmRefreshTimer() {
    if(!window_ || suspended_) return;
    SYSTEMTIME time{}; GetLocalTime(&time);
    const UINT delay=(clock::ShowsSeconds(style_) ? 1u : 60u-time.wSecond)*1000u-time.wMilliseconds;
    SetTimer(window_,kRefreshTimer,std::max(1u,delay),nullptr);
}

void NativeClockWindow::Dispatch(clock::Action action) {
    // Copy before invoking: accepted actions may synchronously stop/dispose this window.
    const auto handler=handler_;
    if(handler) handler(action);
}

void NativeClockWindow::Center() {
    const POINT current{appearance_.x,appearance_.y};
    const HMONITOR monitor=window_ ? MonitorFromWindow(window_,MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(current,MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{}; info.cbSize=sizeof(info);
    if(!GetMonitorInfoW(monitor,&info)) return;
    const POINT position=Constrain({info.rcWork.left+(info.rcWork.right-info.rcWork.left-size_.cx)/2,
                                  info.rcWork.top+(info.rcWork.bottom-info.rcWork.top-size_.cy)/2},size_);
    Dispatch({clock::ActionType::Position,static_cast<int>(std::clamp(position.x+contentOffset_.x,-32768L,32767L)),
              static_cast<int>(std::clamp(position.y+contentOffset_.y,-32768L,32767L))});
}

void NativeClockWindow::CenterHorizontally() {
    const POINT current{appearance_.x,appearance_.y};
    const HMONITOR monitor=window_ ? MonitorFromWindow(window_,MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(current,MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{}; info.cbSize=sizeof(info);
    if(!GetMonitorInfoW(monitor,&info)) return;
    const LONG x=info.rcWork.left+(info.rcWork.right-info.rcWork.left-size_.cx)/2+contentOffset_.x;
    Dispatch({clock::ActionType::Position,static_cast<int>(std::clamp(x,-32768L,32767L)),appearance_.y});
}

void NativeClockWindow::ShowMenu(POINT position) {
    if(menuOpen_ || !window_) return;
    MenuGraphics graphics;
    if(!graphics.valid) return;
    menuOpen_=true;
    const auto alive=alive_;
    const HWND owner=window_;
    const UINT command=LumeWidgetMenu::Show(owner,position,appearance_.x,appearance_.y,
                                          clock::CurrentScalePercent(appearance_,style_),
                                          appearance_.locked,static_cast<int>(style_),appearance_.material,true);
    if(!*alive) return;
    if(window_!=owner || !IsWindow(owner)) { menuOpen_=false; return; }
    clock::Action action{};
    bool accepted=true;
    if(command>=15 && command<15+clock::kStyleCount) action={clock::ActionType::SelectStyle,static_cast<int>(command)-15};
    else if(command>=7 && command<=9) action={clock::ActionType::Material,static_cast<int>(command)-7};
    else if(command==LumeWidgetMenu::AcrylicCommand) action={clock::ActionType::Material,clock::kMaterialAcrylic};
    else if(command>=IDM_LUME_WIDGET_SIZE_FIRST && command<=IDM_LUME_WIDGET_SIZE_LAST)
        action={clock::ActionType::Scale,50+(static_cast<int>(command)-IDM_LUME_WIDGET_SIZE_FIRST)*10};
    else if(command==LumeWidgetMenu::CreateCommand) action={clock::ActionType::Create};
    else if(command==IDM_CLOSESKIN) action={clock::ActionType::Enable,0};
    else if(command==IDM_LUME_WIDGET_LOCK) action={clock::ActionType::Lock,appearance_.locked ? 0 : 1};
    else if(command==11) action={clock::ActionType::OpenSettings};
    else if(command==IDM_LUME_WIDGET_POSITION) {
        int x=appearance_.x,y=appearance_.y;
        accepted=LumeWidgetPositionEditor::Show(owner,x,y);
        action={clock::ActionType::Position,x,y};
    } else if(command==IDM_LUME_WIDGET_COLOR) {
        LumeWidgetColor color{static_cast<BYTE>((appearance_.color>>16)&255),static_cast<BYTE>((appearance_.color>>8)&255),
                              static_cast<BYTE>(appearance_.color&255),static_cast<BYTE>(appearance_.alpha)};
        accepted=LumeWidgetColorPicker::Show(owner,color);
        action={clock::ActionType::Color,(color.red<<16)|(color.green<<8)|color.blue,color.alpha};
    } else if(command==IDM_LUME_WIDGET_CENTER) {
        menuOpen_=false; Center(); return;
    } else if(command==IDM_LUME_WIDGET_CENTER_HORIZONTAL) {
        menuOpen_=false; CenterHorizontally(); return;
    } else accepted=false;
    if(!*alive) return;
    menuOpen_=false;
    if(accepted && window_==owner && IsWindow(owner)) Dispatch(action);
}

LRESULT CALLBACK NativeClockWindow::WindowProc(HWND window,UINT message,WPARAM wparam,LPARAM lparam) {
    auto* self=reinterpret_cast<NativeClockWindow*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if(message==WM_NCCREATE) {
        self=static_cast<NativeClockWindow*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        self->window_=window;
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if(!self) return DefWindowProcW(window,message,wparam,lparam);
    if(message==WM_WINDOWPOSCHANGING) desktop_level::Changing(lparam);  // stays at desktop level when activated
    if(message==widget_corner::Message()) { if(!self->suspended_&&IsWindowVisible(window)) self->Paint(); return 0; }
    if(message==desktop_level::Message()) {
        if(!self->suspended_&&IsWindowVisible(window)) desktop_level::Place(window,false);
        return 0;
    }
    switch(message) {
    case widget_snap::CancelMessage: {
        const auto edges=self->snapEdges_|self->dragSnap_.Edges();
        self->ClearSnapGuides();
        if(edges)self->Paint();
        return 0;
    }
    case widget_snap::Message: {
        const auto source=reinterpret_cast<HWND>(lparam);
        const auto edges=static_cast<unsigned>(wparam)&15u;
        if(!edges&&self->snapSource_!=source)return 0;
        const bool changed=self->snapEdges_!=edges;
        self->snapEdges_=edges;self->snapSource_=edges?source:nullptr;KillTimer(window,kSnapTimer);
        if(wparam&widget_snap::Linger)SetTimer(window,kSnapTimer,260,nullptr);
        if(changed)self->Paint();
        return 0;
    }
    case WM_MOUSEACTIVATE: desktop_level::Select(window);return MA_ACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_TIMER:
        if(wparam==kDragSnapTimer){KillTimer(window,kDragSnapTimer);self->dragSnap_.Clear();self->Paint();return 0;}
        if(wparam==kSnapTimer){KillTimer(window,kSnapTimer);self->snapEdges_=0;self->snapSource_=nullptr;self->Paint();return 0;}
        if(wparam==kRefreshTimer) { KillTimer(window,kRefreshTimer); self->Paint(); self->ArmRefreshTimer(); }
        return 0;
    case WM_TIMECHANGE: self->Paint(); self->ArmRefreshTimer(); return 0;
    case LumeMaterialStatusChangedMessage: self->Paint(); return 0;
    case LumeAcrylicChangedMessage:
        if(self->appearance_.material==clock::kMaterialAcrylic) self->Paint();
        return 0;
    case WM_SETTINGCHANGE:
        if(wparam==SPI_SETDESKWALLPAPER&&self->appearance_.material==clock::kMaterialAcrylic)
            InvalidateAcrylicWallpaper();
        break;
    case WM_DISPLAYCHANGE: self->Paint(); return 0;
    case WM_DPICHANGED:
        self->dpi_=HIWORD(wparam);
        if(self->resize_){self->resize_.reset();if(GetCapture()==window)ReleaseCapture();}
        PostMessageW(window,kRefreshDpi,0,0);return 0;
    case kRefreshDpi: self->Paint(); return 0;
    case WM_SETCURSOR: {
        POINT cursor{};
        if(LOWORD(lparam)==HTCLIENT&&GetCursorPos(&cursor)&&ScreenToClient(window,&cursor)) {
            const auto edges=self->resize_ ? self->resize_->edges : self->ResizeEdges(cursor);
            if(edges){SetCursor(ResizeCursor(edges));return TRUE;}
        }
        break;
    }
    case WM_LBUTTONDOWN:
        if(!self->appearance_.locked && !self->menuOpen_) {
            widget_snap::BeginInteraction(window);
            const POINT client{GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)};
            if(const auto edges=self->ResizeEdges(client)){
                POINT cursor=client;
                RECT bounds{};
                if(!ClientToScreen(window,&cursor)||!GetWindowRect(window,&bounds))return 0;
                self->resize_=ResizeGesture{edges,bounds,cursor,self->appearance_};
                SetCapture(window);
                if(GetCapture()==window)SetCursor(ResizeCursor(edges));
                else self->resize_.reset();
                return 0;
            }
            RECT bounds{}; GetWindowRect(window,&bounds);
            GetCursorPos(&self->dragCursor_); self->dragOrigin_={bounds.left,bounds.top};
            self->dragging_=true; SetCapture(window);
        }
        return 0;
    case WM_MOUSEMOVE:
        if(self->resize_&&GetCapture()==window) {
            self->PreviewResize({GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)});return 0;
        }
        if(self->dragging_&&!self->appearance_.locked&&!self->suspended_&&GetCapture()==window) {
            POINT cursor{}; GetCursorPos(&cursor);
            const auto position=self->Constrain({self->dragOrigin_.x+cursor.x-self->dragCursor_.x,
                                                self->dragOrigin_.y+cursor.y-self->dragCursor_.y},self->size_);
            RECT moving{position.x,position.y,position.x+self->size_.cx,position.y+self->size_.cy};
            SendMessageW(window,WM_MOVING,0,reinterpret_cast<LPARAM>(&moving));
            SetWindowPos(window,nullptr,moving.left,moving.top,0,0,SWP_NOACTIVATE|SWP_NOSIZE|SWP_NOZORDER);
            if(self->appearance_.material==clock::kMaterialAcrylic) self->Paint();
        }
        return 0;
    case WM_MOVING:
        if(!self->appearance_.locked&&!self->suspended_) {
            const auto edges=self->dragSnap_.Edges();
            self->dragSnap_.Move(*reinterpret_cast<RECT*>(lparam));
            if(edges!=self->dragSnap_.Edges())self->Paint();
            return TRUE;
        }
        break;
    case WM_LBUTTONUP:
        if(self->resize_) {
            self->PreviewResize({GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)});
            self->EndResize(true);
            return 0;
        }
        if(self->dragging_) {
            self->dragging_=false; ReleaseCapture();
            self->dragSnap_.Clear(true);
            if(self->dragSnap_.Edges())SetTimer(window,kDragSnapTimer,260,nullptr);
            RECT bounds{}; GetWindowRect(window,&bounds);
            self->Dispatch({clock::ActionType::Position,static_cast<int>(std::clamp(bounds.left+self->contentOffset_.x,-32768L,32767L)),
                           static_cast<int>(std::clamp(bounds.top+self->contentOffset_.y,-32768L,32767L))});
        }
        return 0;
    case WM_CAPTURECHANGED:
        if(self->resize_)self->EndResize(false);
        if(self->dragging_) { self->dragging_=false;self->dragSnap_.Clear();self->Paint(); }
        return 0;
    case WM_CANCELMODE:
        if(self->resize_){self->EndResize(false);return 0;}
        break;
    case WM_CONTEXTMENU: {
        POINT position{GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)};
        if(position.x==-1 && position.y==-1) GetCursorPos(&position);
        self->ShowMenu(position); return 0;
    }
    case WM_CLOSE: self->Dispatch({clock::ActionType::Enable,0}); return 0;
    case WM_NCDESTROY:
        ForgetAcrylicWindow(window);
        self->resize_.reset();
        desktop_level::Forget(window);
        KillTimer(window,kRefreshTimer);
        KillTimer(window,kSnapTimer);
        KillTimer(window,kDragSnapTimer);self->dragSnap_.Clear();
        RemovePropW(window,widget_snap::Capability);
        RemovePropW(window,widget_snap::ActiveEdges);
        SetWindowLongPtrW(window,GWLP_USERDATA,0);
        self->window_=nullptr;
        break;
    default: break;
    }
    return DefWindowProcW(window,message,wparam,lparam);
}
} // namespace lume::platform::windows
