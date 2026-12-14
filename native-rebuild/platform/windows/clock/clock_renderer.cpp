#include "platform/windows/clock/clock_renderer.h"
#include "platform/windows/widget_ui/widget_corner.h"
#include <d2d1.h>
#include <dwrite_1.h>
#include <wincodec.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <set>
#include <string>
#include <utility>

namespace lume::platform::windows {
namespace {
template<class T> class Com {
public:
    ~Com() { if (value_) value_->Release(); }
    T* operator->() const { return value_; }
    T* get() const { return value_; }
    T** put() { if (value_) value_->Release(); value_=nullptr; return &value_; }
private:
    T* value_=nullptr;
};

class FontEnumerator final : public IDWriteFontFileEnumerator {
public:
    FontEnumerator(IDWriteFactory* factory, std::vector<std::wstring> files)
        : factory_(factory), files_(std::move(files)) { factory_->AddRef(); }
    ~FontEnumerator() { if (current_) current_->Release(); factory_->Release(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (!result) return E_POINTER;
        *result=nullptr;
        if (iid==__uuidof(IUnknown) || iid==__uuidof(IDWriteFontFileEnumerator)) {
            *result=static_cast<IDWriteFontFileEnumerator*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override { const ULONG count=--references_; if (!count) delete this; return count; }
    HRESULT STDMETHODCALLTYPE MoveNext(BOOL* current) override {
        if (!current) return E_POINTER;
        *current=FALSE;
        if (current_) { current_->Release(); current_=nullptr; }
        if (index_>=files_.size()) return S_OK;
        const HRESULT result=factory_->CreateFontFileReference(files_[index_++].c_str(),nullptr,&current_);
        if (SUCCEEDED(result)) *current=TRUE;
        return result;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentFontFile(IDWriteFontFile** file) override {
        if (!file) return E_POINTER;
        *file=current_; if (current_) current_->AddRef();
        return current_ ? S_OK : E_FAIL;
    }
private:
    std::atomic<ULONG> references_{1};
    IDWriteFactory* factory_;
    std::vector<std::wstring> files_;
    std::size_t index_=0;
    IDWriteFontFile* current_=nullptr;
};

class FontLoader final : public IDWriteFontCollectionLoader {
public:
    explicit FontLoader(std::vector<std::wstring> files) : files_(std::move(files)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (!result) return E_POINTER;
        *result=nullptr;
        if (iid==__uuidof(IUnknown) || iid==__uuidof(IDWriteFontCollectionLoader)) {
            *result=static_cast<IDWriteFontCollectionLoader*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override { const ULONG count=--references_; if (!count) delete this; return count; }
    HRESULT STDMETHODCALLTYPE CreateEnumeratorFromKey(IDWriteFactory* factory, const void*, UINT32,
                                                       IDWriteFontFileEnumerator** result) override {
        if (!result) return E_POINTER;
        *result=new FontEnumerator(factory,files_); return S_OK;
    }
private:
    std::atomic<ULONG> references_{1};
    std::vector<std::wstring> files_;
};

const wchar_t* const kFontFiles[]={L"GeosansLight.ttf",L"Ruthligos.ttf",L"Quicksand.otf",
    L"Anurati.otf",L"Allura.otf",L"Futurist Fixed-width.ttf"};
const wchar_t* const kFamilies[]={L"GeosansLight",L"Ruthligos",L"Quicksand",L"Anurati",L"Allura",L"Futurist Fixed-width"};

const wchar_t* const kCuratedSystemFamilies[]={
    L"SF Pro Display", L"SF Pro Rounded", L"DIN Alternate", L"DIN Condensed", L"Orbitron", L"Bebas Neue",
    L"Oswald", L"Montserrat", L"Inter", L"Poppins", L"Roboto", L"HarmonyOS Sans", L"Maple Mono",
    L"Bahnschrift", L"Bahnschrift Condensed", L"Bahnschrift Light", L"Bahnschrift SemiBold",
    L"MiSans", L"JetBrains Mono", L"JetBrains Mono NL Medium", L"Cascadia Code", L"Cascadia Mono",
    L"Agency FB", L"Century Gothic", L"Bodoni MT", L"Bodoni MT Condensed", L"Copperplate Gothic Bold",
    L"Franklin Gothic Medium", L"Gill Sans MT", L"OCR A Extended", L"Impact",
    L"Segoe UI Variable Display", L"Tw Cen MT", L"Consolas", L"Georgia"
};

std::wstring Utf8ToWide(std::string_view input) {
    if (input.empty()) return {};
    const int needed=MultiByteToWideChar(CP_UTF8,0,input.data(),static_cast<int>(input.size()),nullptr,0);
    if (needed<=0) return {};
    std::wstring output(static_cast<std::size_t>(needed),L'\0');
    MultiByteToWideChar(CP_UTF8,0,input.data(),static_cast<int>(input.size()),output.data(),needed);
    return output;
}

std::string WideToUtf8(std::wstring_view input) {
    if (input.empty()) return {};
    const int needed=WideCharToMultiByte(CP_UTF8,0,input.data(),static_cast<int>(input.size()),nullptr,0,nullptr,nullptr);
    if (needed<=0) return {};
    std::string output(static_cast<std::size_t>(needed),'\0');
    WideCharToMultiByte(CP_UTF8,0,input.data(),static_cast<int>(input.size()),output.data(),needed,nullptr,nullptr);
    return output;
}

std::filesystem::path ExecutableDirectory() {
    wchar_t module[32768]{};
    const DWORD length=GetModuleFileNameW(nullptr,module,32768);
    if (length==0) return std::filesystem::current_path();
    return std::filesystem::path(std::wstring(module,length)).parent_path();
}

std::filesystem::path FontDirectory() {
    const auto adjacent=ExecutableDirectory()/L"ui"/L"assets"/L"fonts";
    if (std::filesystem::is_directory(adjacent)) return adjacent;
    return std::filesystem::current_path()/L"ui"/L"assets"/L"fonts";
}

bool IsFontExtension(const std::filesystem::path& path) {
    auto ext=path.extension().wstring();
    for (auto& ch:ext) ch=static_cast<wchar_t>(std::towlower(ch));
    return ext==L".ttf" || ext==L".otf" || ext==L".ttc";
}

std::vector<std::wstring> ScanCustomFontFiles() {
    std::vector<std::wstring> files;
    std::error_code ec;
    const auto dir=ClockRenderer::CustomFontsDirectory();
    if (!std::filesystem::is_directory(dir,ec)) return files;
    for (const auto& entry:std::filesystem::directory_iterator(dir,ec)) {
        if (ec) break;
        if (entry.is_regular_file(ec) && IsFontExtension(entry.path())) {
            files.push_back(entry.path().wstring());
        }
    }
    std::sort(files.begin(),files.end());
    return files;
}

std::vector<std::string> ReadCollectionFamilyNames(IDWriteFontCollection* collection) {
    std::vector<std::string> names;
    if (!collection) return names;
    const UINT32 count=collection->GetFontFamilyCount();
    std::set<std::string> seen;
    for (UINT32 i=0;i<count;++i) {
        Com<IDWriteFontFamily> family;
        Com<IDWriteLocalizedStrings> strings;
        if (FAILED(collection->GetFontFamily(i,family.put())) || FAILED(family->GetFamilyNames(strings.put()))) continue;
        UINT32 index=0;
        BOOL exists=FALSE;
        if (FAILED(strings->FindLocaleName(L"en-us",&index,&exists)) || !exists) index=0;
        UINT32 len=0;
        if (FAILED(strings->GetStringLength(index,&len)) || len==0 || len>120) continue;
        std::wstring wide(static_cast<std::size_t>(len)+1,L'\0');
        if (FAILED(strings->GetString(index,wide.data(),len+1))) continue;
        wide.resize(len);
        const auto utf8=WideToUtf8(wide);
        if (!utf8.empty() && clock::ValidFontFamily(utf8) && seen.insert(utf8).second) {
            names.push_back(utf8);
        }
    }
    return names;
}

bool CollectionHasFamily(IDWriteFontCollection* collection, const wchar_t* family) {
    if (!collection || !family || !*family) return false;
    UINT32 index=0;
    BOOL exists=FALSE;
    return SUCCEEDED(collection->FindFamilyName(family,&index,&exists)) && exists!=FALSE;
}

std::wstring Two(unsigned value) { wchar_t buffer[16]{}; std::swprintf(buffer,16,L"%02u",value); return buffer; }
std::wstring Upper(std::wstring text) {
    for (auto& character:text) if(character>=L'a' && character<=L'z') character-=L'a'-L'A';
    return text;
}
const wchar_t* const kDays[]={L"Sunday",L"Monday",L"Tuesday",L"Wednesday",L"Thursday",L"Friday",L"Saturday"};
const wchar_t* const kWeekdays[]={L"周日",L"周一",L"周二",L"周三",L"周四",L"周五",L"周六"};
const wchar_t* const kMonths[]={L"January",L"February",L"March",L"April",L"May",L"June",L"July",L"August",L"September",L"October",L"November",L"December"};


// The first city Windows names for the current time zone ("北京" for China
// Standard Time), for the city card. Empty when Windows gives none.
std::wstring ZoneCity() {
    DYNAMIC_TIME_ZONE_INFORMATION zone{};
    if (GetDynamicTimeZoneInformation(&zone)==TIME_ZONE_ID_INVALID || !zone.TimeZoneKeyName[0]) return {};
    const std::wstring path=std::wstring(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones\\")+zone.TimeZoneKeyName;
    HKEY key=nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),0,KEY_READ,&key)!=ERROR_SUCCESS) return {};
    wchar_t display[256]{};
    DWORD bytes=sizeof(display)-sizeof(wchar_t);
    // The localized name first; the stored one is in the install language.
    if (RegLoadMUIStringW(key,L"MUI_Display",display,sizeof(display),nullptr,0,nullptr)!=ERROR_SUCCESS &&
        RegGetValueW(key,nullptr,L"Display",RRF_RT_REG_SZ,nullptr,display,&bytes)!=ERROR_SUCCESS) display[0]=0;
    RegCloseKey(key);
    std::wstring text=display;
    if (const auto offset=text.find(L')'); offset!=std::wstring::npos) text.erase(0,offset+1);
    if (const auto end=text.find_first_of(L",，、;；"); end!=std::wstring::npos) text.erase(end);
    const auto first=text.find_first_not_of(L' ');
    if (first==std::wstring::npos) return {};
    return text.substr(first,text.find_last_not_of(L' ')-first+1);
}

// The dial and text share a square design. The caller centres that design
// inside the independently sized panel and supplies its side in DIP.
bool DrawCard(IDWriteFactory* write, ID2D1Factory* factory, ID2D1RenderTarget* target, clock::Style style,
              const clock::Appearance& appearance, const SYSTEMTIME& time, float size,
              const std::wstring& customFamily, IDWriteFontCollection* customCollection) {
    const float unit=size/170.0f;
    const int rgb=appearance.customColor ? appearance.color : 0xffffff;
    const float opacity=appearance.customColor ? static_cast<float>(appearance.alpha)/255.0f : 1.0f;
    const auto tint=[&](float alpha) {
        return D2D1::ColorF(static_cast<float>((rgb>>16)&255)/255.0f,static_cast<float>((rgb>>8)&255)/255.0f,
                            static_cast<float>(rgb&255)/255.0f,alpha*opacity);
    };
    Com<ID2D1SolidColorBrush> brush;
    if (FAILED(target->CreateSolidColorBrush(tint(1),brush.put()))) return false;
    const auto text=[&](const std::wstring& value,float points,DWRITE_FONT_WEIGHT weight,float centerX,float centerY,
                        float boxWidth,float alpha,const wchar_t* family=L"Segoe UI",bool leading=false,bool allowCustomFont=true) {
        const wchar_t* activeFamily=(allowCustomFont && !customFamily.empty()) ? customFamily.c_str() : family;
        IDWriteFontCollection* activeCollection=(allowCustomFont && !customFamily.empty()) ? customCollection : nullptr;
        Com<IDWriteTextFormat> format;
        Com<IDWriteTextLayout> layout;
        const float boxHeight=points*unit*2.0f;
        if (FAILED(write->CreateTextFormat(activeFamily,activeCollection,weight,DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,
                points*unit,L"zh-CN",format.put()))) return false;
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        // `leading`: centerX is the left edge of the text instead of its middle.
        format->SetTextAlignment(leading ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (FAILED(write->CreateTextLayout(value.c_str(),static_cast<UINT32>(value.size()),format.get(),
                boxWidth*unit,boxHeight,layout.put()))) return false;
        Com<IDWriteTypography> typography;
        if (SUCCEEDED(write->CreateTypography(typography.put())) &&
            SUCCEEDED(typography->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES,1})))
            layout->SetTypography(typography.get(),{0,static_cast<UINT32>(value.size())});
        brush->SetColor(tint(alpha));
        target->DrawTextLayout(D2D1::Point2F((leading ? centerX : centerX-boxWidth/2)*unit,centerY*unit-boxHeight/2),layout.get(),brush.get(),
                               D2D1_DRAW_TEXT_OPTIONS_NONE);
        return true;
    };
    if (style==clock::Style::DigitalCard) {
        return text(std::to_wstring(time.wMonth)+L"月"+std::to_wstring(time.wDay)+L"日 "+kWeekdays[time.wDayOfWeek],
                    13,DWRITE_FONT_WEIGHT_SEMI_BOLD,85,50,170,0.72f,L"Microsoft YaHei UI",false,false) &&
            text(std::to_wstring(time.wHour)+L":"+Two(time.wMinute),54,DWRITE_FONT_WEIGHT_SEMI_BOLD,85,96,170,1);
    }
    if (style==clock::Style::CityCard) {
        static const std::wstring zone=ZoneCity();
        const std::wstring date=std::to_wstring(time.wMonth)+L"月"+std::to_wstring(time.wDay)+L"日 "+kWeekdays[time.wDayOfWeek];
        return text(Two(time.wHour)+L":"+Two(time.wMinute),47,DWRITE_FONT_WEIGHT_LIGHT,20,70,150,1,L"Segoe UI",true,true) &&
            text(zone.empty() ? L"本地时间" : zone,14.5f,DWRITE_FONT_WEIGHT_BOLD,22,118,140,1,L"Microsoft YaHei UI",true,false) &&
            text(date,11.5f,DWRITE_FONT_WEIGHT_NORMAL,22,139,140,0.74f,L"Microsoft YaHei UI",true,false);
    }
    Com<ID2D1StrokeStyle> round;
    if (FAILED(factory->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND),nullptr,0,round.put()))) return false;
    constexpr float pi=3.14159265358979f;
    constexpr float center=85,radius=71;
    const auto at=[&](float degrees,float distance) {
        const float angle=degrees*pi/180.0f;
        return D2D1::Point2F((center+std::sin(angle)*distance)*unit,(center-std::cos(angle)*distance)*unit);
    };
    if (style==clock::Style::AnalogSquare) {
        // Numerals stand on a square track, like a square watch face.
        constexpr float half=62;
        for (int hour=1;hour<=12;++hour) {
            const float angle=static_cast<float>(hour)*30.0f*pi/180.0f;
            const float x=std::sin(angle),y=-std::cos(angle),reach=half/std::max(std::abs(x),std::abs(y));
            if (!text(std::to_wstring(hour),15,DWRITE_FONT_WEIGHT_SEMI_BOLD,center+x*reach,center+y*reach,34,
                      hour%3==0 ? 1.0f : 0.78f)) return false;
        }
    } else {
        const bool numerals=style==clock::Style::AnalogClassic;
        for (int tick=0;tick<60;++tick) {
            const bool hour=tick%5==0,quarter=tick%15==0;
            if (!numerals && !hour) continue;
            brush->SetColor(tint(numerals ? (hour ? 0.95f : 0.42f) : (quarter ? 1.0f : 0.6f)));
            const float inner=numerals ? (hour ? radius-6 : radius-3.5f) : radius-(quarter ? 13.0f : 10.0f);
            target->DrawLine(at(static_cast<float>(tick)*6,inner),at(static_cast<float>(tick)*6,radius),brush.get(),
                             (numerals ? (hour ? 2.0f : 1.0f) : (quarter ? 3.2f : 2.4f))*unit,round.get());
        }
        if (numerals) for (int hour=1;hour<=12;++hour) {
            const float angle=static_cast<float>(hour)*30.0f*pi/180.0f;
            if (!text(std::to_wstring(hour),14,DWRITE_FONT_WEIGHT_SEMI_BOLD,center+std::sin(angle)*(radius-19),
                      center-std::cos(angle)*(radius-19),34,1)) return false;
        }
    }
    const float seconds=static_cast<float>(time.wSecond),minutes=static_cast<float>(time.wMinute)+seconds/60.0f;
    const float hours=static_cast<float>(time.wHour%12)+minutes/60.0f;
    const auto hand=[&](float degrees,float length,float tail,float width,const D2D1_COLOR_F& color) {
        brush->SetColor(D2D1::ColorF(0,0,0,0.16f*color.a));
        const auto from=at(degrees+180,tail),to=at(degrees,length);
        target->DrawLine(D2D1::Point2F(from.x,from.y+1.2f*unit),D2D1::Point2F(to.x,to.y+1.2f*unit),brush.get(),width*unit,round.get());
        brush->SetColor(color);
        target->DrawLine(from,to,brush.get(),width*unit,round.get());
    };
    const float reach=style==clock::Style::AnalogSquare ? 50.0f : style==clock::Style::AnalogClassic ? 46.0f : 56.0f;
    // Hour and minute hands: a slim stem from the hub, then a rounded blade.
    const auto blade=[&](float degrees,float length,float width) {
        hand(degrees,15,0,2.2f,tint(1));
        hand(degrees,length,-13,width,tint(1));
    };
    blade(hours*30,reach*0.62f,6.4f);
    blade(minutes*6,reach,5.0f);
    const auto red=D2D1::ColorF(1.0f,0.27f,0.23f,opacity);
    hand(seconds*6,reach+5,13,1.5f,red);
    brush->SetColor(tint(1));
    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(center*unit,center*unit),4.2f*unit,4.2f*unit),brush.get());
    brush->SetColor(red);
    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(center*unit,center*unit),2.6f*unit,2.6f*unit),brush.get());
    return true;
}

bool InsideRounded(float x,float y,float width,float height,float radius) {
    if (x<0 || y<0 || x>width || y>height) return false;
    const float dx=std::max(radius-x,x-(width-radius)),dy=std::max(radius-y,y-(height-radius));
    return dx<=0 || dy<=0 || dx*dx+dy*dy<=radius*radius;
}
}

struct ClockRenderer::State {
    HRESULT apartment=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    Com<IDWriteFactory> write;
    Com<ID2D1Factory> draw;
    Com<IWICImagingFactory> wic;
    Com<IDWriteFontCollection> collection;
    FontLoader* loader=nullptr;
    bool registered=false;
    Com<IDWriteFontCollection> customCollection;
    FontLoader* customLoader=nullptr;
    bool customRegistered=false;
    int customKey=100;
    void LoadCustomCollection() {
        customCollection.put();
        if (customRegistered && write.get()) {
            write->UnregisterFontCollectionLoader(customLoader);
            customRegistered=false;
        }
        if (customLoader) { customLoader->Release(); customLoader=nullptr; }
        auto files=ScanCustomFontFiles();
        if (files.empty() || !write.get()) return;
        customLoader=new FontLoader(std::move(files));
        if (FAILED(write->RegisterFontCollectionLoader(customLoader))) {
            customLoader->Release(); customLoader=nullptr; return;
        }
        customRegistered=true;
        ++customKey;
        if (FAILED(write->CreateCustomFontCollection(customLoader,&customKey,sizeof(customKey),customCollection.put()))) {
            customCollection.put();
        }
    }
    IDWriteFontCollection* ResolveCollection(const wchar_t* family) const {
        if (customCollection.get() && CollectionHasFamily(customCollection.get(),family)) return customCollection.get();
        if (collection.get() && CollectionHasFamily(collection.get(),family)) return collection.get();
        return nullptr;
    }
    ~State() {
        customCollection.put();
        if (customRegistered && write.get()) write->UnregisterFontCollectionLoader(customLoader);
        if (customLoader) customLoader->Release();
        collection.put();
        if (registered) write->UnregisterFontCollectionLoader(loader);
        if (loader) loader->Release();
        wic.put(); draw.put(); write.put();
        if (SUCCEEDED(apartment)) CoUninitialize();
    }
};

ClockRenderer::ClockRenderer() = default;
ClockRenderer::~ClockRenderer() = default;

bool ClockRenderer::Initialize() {
    if (state_) return true;
    auto candidate=std::make_unique<State>();
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED,__uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(candidate->write.put()))) ||
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,candidate->draw.put())) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
            __uuidof(IWICImagingFactory),reinterpret_cast<void**>(candidate->wic.put())))) return false;
    std::vector<std::wstring> files;
    const auto directory=FontDirectory();
    for (const auto* name:kFontFiles) {
        const auto path=directory/name;
        if (!std::filesystem::is_regular_file(path)) return false;
        files.push_back(path.wstring());
    }
    candidate->loader=new FontLoader(std::move(files));
    if (FAILED(candidate->write->RegisterFontCollectionLoader(candidate->loader))) return false;
    candidate->registered=true;
    const int key=1;
    if (FAILED(candidate->write->CreateCustomFontCollection(candidate->loader,&key,sizeof(key),candidate->collection.put()))) return false;
    // DirectWrite otherwise silently substitutes a system face. Require every original family.
    for (const auto* family:kFamilies) {
        UINT32 index=0; BOOL exists=FALSE;
        if (FAILED(candidate->collection->FindFamilyName(family,&index,&exists)) || !exists) return false;
    }
    candidate->LoadCustomCollection();
    state_=std::move(candidate);
    return true;
}

void ClockRenderer::ReloadCustomFonts() {
    if (state_) state_->LoadCustomCollection();
}

std::filesystem::path ClockRenderer::CustomFontsDirectory() {
    return ExecutableDirectory()/L"Data"/L"fonts";
}

std::vector<ClockFontOption> ClockRenderer::AvailableFonts() {
    std::vector<ClockFontOption> result;
    std::set<std::string> seen;

    Com<IDWriteFactory> write;
    if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED,__uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(write.put())))) {
        // 1. User-supplied custom fonts under Data/fonts/
        auto customFiles=ScanCustomFontFiles();
        if (!customFiles.empty()) {
            auto* loader=new FontLoader(std::move(customFiles));
            if (SUCCEEDED(write->RegisterFontCollectionLoader(loader))) {
                Com<IDWriteFontCollection> customCol;
                const int key=777;
                if (SUCCEEDED(write->CreateCustomFontCollection(loader,&key,sizeof(key),customCol.put()))) {
                    for (const auto& name:ReadCollectionFamilyNames(customCol.get())) {
                        if (seen.insert(name).second) result.push_back({name,"custom"});
                    }
                }
                write->UnregisterFontCollectionLoader(loader);
            }
            loader->Release();
        }
        // 2. Bundled art fonts
        for (const auto* family:kFamilies) {
            const auto name=WideToUtf8(family);
            if (!name.empty() && seen.insert(name).second) result.push_back({name,"bundled"});
        }
        // 3. Curated system fonts that actually exist on this Windows machine
        Com<IDWriteFontCollection> sysCol;
        if (SUCCEEDED(write->GetSystemFontCollection(sysCol.put(),FALSE))) {
            for (const auto* family:kCuratedSystemFamilies) {
                if (CollectionHasFamily(sysCol.get(),family)) {
                    const auto name=WideToUtf8(family);
                    if (!name.empty() && seen.insert(name).second) result.push_back({name,"system"});
                }
            }
        }
    } else {
        for (const auto* family:kFamilies) {
            const auto name=WideToUtf8(family);
            if (!name.empty() && seen.insert(name).second) result.push_back({name,"bundled"});
        }
    }
    return result;
}

bool ClockRenderer::Render(clock::Style style, const clock::Appearance& appearance,
                           const SYSTEMTIME& time, unsigned dpi, ClockBitmap& bitmap, bool interactive) {
    if (!clock::ValidAppearance(appearance) || clock::Index(style)>=clock::kStyleCount || dpi<48 || dpi>768 ||
        time.wMonth<1 || time.wMonth>12 || time.wDayOfWeek>6 || time.wHour>23 || time.wMinute>59 || time.wSecond>59 || !Initialize()) return false;
    const float scale=static_cast<float>(appearance.scale)/100.0f;
    const bool modern=style==clock::Style::Simple || style==clock::Style::LargeDate;
    const bool card=clock::IsCard(style);
    // Each text style is designed on its own box and fitted into the strip:
    // unit is the size of one design unit, width and height the fitted box.
    // Mond was drawn 720 wide with its letters far apart; on the strip the
    // letters close up so the weekday can be set large.
    const float designWidth=style==clock::Style::Welfare ? 360.0f : style==clock::Style::Mond ? 430.0f : modern ? 440.0f : 520.0f;
    const float designHeight=style==clock::Style::Welfare ? 150.0f : style==clock::Style::Mond ? 165.0f : modern ? 152.0f : 225.0f;
    const float baseWidth=appearance.legacySize ? 320.0f : 400.0f;
    const float baseHeight=appearance.legacySize ? 152.0f : 190.0f;
    const float stripWidth=baseWidth*scale,stripHeight=baseHeight*scale;
    float unit=card ? scale : scale*std::min((baseWidth-32.0f)/designWidth,(baseHeight-28.0f)/designHeight);
    float width=designWidth*unit;
    float height=designHeight*unit;
    struct Line { Com<IDWriteTextLayout> layout; D2D1_COLOR_F tint{}; float y=0; };
    std::vector<std::unique_ptr<Line>> lines;
    // How far the ink reaches past each side of the design box; negative
    // where it stays inside. Measured, so the block is centred by what shows.
    constexpr float kNoInk=-1.0e9f;
    float left=kNoInk,top=kNoInk,right=kNoInk,bottom=kNoInk;
    const auto day=std::wstring(kDays[time.wDayOfWeek]);
    const auto month=std::wstring(kMonths[time.wMonth-1]);
    const auto time24=Two(time.wHour)+L":"+Two(time.wMinute);
    const std::wstring customFamily=Utf8ToWide(appearance.fontFamily);
    IDWriteFontCollection* const customCollection=customFamily.empty() ? nullptr : state_->ResolveCollection(customFamily.c_str());
    bool success=true;
    auto line=[&](const std::wstring& text,const wchar_t* family,float points,float y,float spacing,int color,int alpha,
                  DWRITE_FONT_WEIGHT weight=DWRITE_FONT_WEIGHT_NORMAL,bool allowCustomFont=true) {
        const wchar_t* activeFamily=(allowCustomFont && !customFamily.empty()) ? customFamily.c_str() : family;
        IDWriteFontCollection* activeCollection=(allowCustomFont && !customFamily.empty())
            ? customCollection : (modern ? nullptr : state_->collection.get());
        Com<IDWriteTextFormat> format;
        auto prepared=std::make_unique<Line>();
        Com<IDWriteTextLayout1> spaced;
        const int rgb=appearance.customColor ? appearance.color : color;
        const float opacity=static_cast<float>(alpha*(appearance.customColor ? appearance.alpha : 255))/(255.0f*255.0f);
        const auto tint=D2D1::ColorF(static_cast<float>((rgb>>16)&255)/255.0f,static_cast<float>((rgb>>8)&255)/255.0f,
                                    static_cast<float>(rgb&255)/255.0f,opacity);
        if (FAILED(state_->write->CreateTextFormat(activeFamily,activeCollection,weight,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,points*(4.0f/3.0f)*unit,L"en-US",format.put()))) { success=false; return; }
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        if (FAILED(state_->write->CreateTextLayout(text.c_str(),static_cast<UINT32>(text.size()),format.get(),width,height-y*unit,prepared->layout.put())) ||
            FAILED(prepared->layout->QueryInterface(__uuidof(IDWriteTextLayout1),reinterpret_cast<void**>(spaced.put())))) { success=false; return; }
        if (FAILED(spaced->SetCharacterSpacing(spacing*unit,spacing*unit,0,{0,static_cast<UINT32>(text.size())}))) { success=false; return; }
        if(modern) {
            Com<IDWriteTypography> typography;
            if(FAILED(state_->write->CreateTypography(typography.put())) ||
               FAILED(typography->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES,1})) ||
               FAILED(prepared->layout->SetTypography(typography.get(),{0,static_cast<UINT32>(text.size())}))) {
                success=false; return;
            }
        }
        DWRITE_OVERHANG_METRICS overflow{};
        if (FAILED(prepared->layout->GetOverhangMetrics(&overflow))) { success=false; return; }
        left=std::max(left,overflow.left); right=std::max(right,overflow.right);
        top=std::max(top,overflow.top-y*unit); bottom=std::max(bottom,overflow.bottom);
        prepared->tint=tint; prepared->y=y*unit;
        lines.push_back(std::move(prepared));
    };
    // Styles with seconds are measured with every digit a zero: the size and
    // place of the block then do not follow the shape of the passing digits.
    bool reference=modern;
    const auto seconds=[&] { return reference ? std::wstring(L"00:00:00") : time24+L":"+Two(time.wSecond); };
    const auto compose=[&] {
    if (style==clock::Style::Welfare) {
        line(time24,L"GeosansLight",40,50,1,0xffffff,255);
        line(Two(time.wDay)+L" "+month,L"GeosansLight",20,105,1,0xffffff,255);
        line(day,L"Ruthligos",70,0,1,0xffffff,90);
    } else if (style==clock::Style::Mond) {
        line(Upper(day),L"Anurati",40*1.06f,0,5,0xffffff,255);
        line(Upper(Two(time.wDay)+L"  "+month+L",  "+std::to_wstring(time.wYear)+L"."),L"Quicksand",19*1.06f,72*1.06f,0,0xffffff,255);
        line(L"- "+time24+L" -",L"Quicksand",21*1.06f,116*1.06f,0,0xffffff,255);
    } else if (style==clock::Style::InsideDream) {
        line(day,L"Allura",480*0.2f,0,0,0xffffff,255);
        line(Upper(Two(time.wDay)+L" "+month+L","+std::to_wstring(time.wYear)+L"."),L"Futurist Fixed-width",60*0.2f,800*0.2f,-1,0xa8b5db,255);
        line(Two(time.wHour%12==0 ? 12 : time.wHour%12)+L":"+Two(time.wMinute)+(time.wHour<12 ? L"|AM" : L"|PM"),
             L"Futurist Fixed-width",80*0.2f,910*0.2f,0,0xffffff,255);
    } else if (style==clock::Style::Simple) {
        line(std::to_wstring(time.wMonth)+L"月"+std::to_wstring(time.wDay)+L"日 "+kWeekdays[time.wDayOfWeek],
             L"Microsoft YaHei UI",14,8,0,0xffffff,195,DWRITE_FONT_WEIGHT_SEMI_BOLD,false);
        line(seconds(),L"Segoe UI",60,36,0,0xffffff,255,DWRITE_FONT_WEIGHT_BOLD);
    } else if (style==clock::Style::LargeDate) {
        line(seconds(),L"Segoe UI",66,0,0,0xffffff,255,DWRITE_FONT_WEIGHT_BOLD);
        line(std::to_wstring(time.wYear)+L"."+Two(time.wMonth)+L"."+Two(time.wDay),
             L"Segoe UI",18,116,0,0xffffff,255,DWRITE_FONT_WEIGHT_BOLD);
    }
    };
    compose();
    if (!success) return false;
    if (!card) {
        // Script faces have long swashes outside their advance widths. Where
        // they would leave the strip, the whole block is set a little smaller.
        // The ink is set to fill the strip less an even margin on every side,
        // whatever the style's own box and however long the weekday is.
        const float needWidth=width+left+right,needHeight=height+top+bottom;
        const float fit=std::clamp(std::min((stripWidth-64.0f*scale)/needWidth,(stripHeight-52.0f*scale)/needHeight),0.4f,1.6f);
        if (std::abs(fit-1.0f)>0.01f) {
            unit*=fit; width=designWidth*unit; height=designHeight*unit;
            lines.clear(); left=top=right=bottom=kNoInk;
            compose();
            if (!success) return false;
        }
        if (reference) {
            // Same layout boxes, the real digits; the measured extents stay.
            const float l=left,t=top,r=right,b=bottom;
            reference=false; lines.clear();
            compose();
            if (!success) return false;
            left=l; top=t; right=r; bottom=b;
        }
    }
    const bool panel=appearance.material!=clock::kMaterialNone;
    // The window is the strip itself (or the card); the text block is centred
    // on it by its ink, so a swash on one side does not push it off centre.
    const float pixelScale=static_cast<float>(dpi)/96.0f;
    const float fullWidth=card ? clock::CardWidth(appearance) : stripWidth;
    const float fullHeight=card ? clock::CardHeight(appearance) : stripHeight;
    const float drawX=card ? 0.0f : std::round(((fullWidth-width)/2+(left-right)/2)*pixelScale)/pixelScale;
    const float drawY=card ? 0.0f : std::round(((fullHeight-height)/2+(top-bottom)/2)*pixelScale)/pixelScale;
    bitmap.originX=0;
    bitmap.originY=0;
    bitmap.width=static_cast<unsigned>(std::ceil(fullWidth*pixelScale));
    bitmap.height=static_cast<unsigned>(std::ceil(fullHeight*pixelScale));
    bitmap.panel=panel;
    const bool hitBody=panel || (interactive && (!appearance.customColor || appearance.alpha!=0));
    bitmap.cornerRadius=0;
    if (hitBody) {
        bitmap.cornerRadius=card ? widget_corner::PanelRadius(glassScope_,fullWidth,fullHeight) :
            std::min(widget_corner::Resolve(glassScope_,22.0f*scale,scale),std::min(fullWidth,fullHeight)/2.0f);
    }
    Com<IWICBitmap> surface;
    Com<ID2D1RenderTarget> target;
    if (FAILED(state_->wic->CreateBitmap(bitmap.width,bitmap.height,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,surface.put()))) return false;
    auto properties=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),static_cast<float>(dpi),static_cast<float>(dpi));
    if (FAILED(state_->draw->CreateWicBitmapRenderTarget(surface.get(),properties,target.put()))) return false;
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0,0,0,0));
    if (card) {
        const float side=std::min(fullWidth,fullHeight);
        target->SetTransform(D2D1::Matrix3x2F::Translation((fullWidth-side)/2,(fullHeight-side)/2));
        success=DrawCard(state_->write.get(),state_->draw.get(),target.get(),style,appearance,time,side,customFamily,customCollection);
    }
    for (const auto& prepared:lines) {
        Com<ID2D1SolidColorBrush> brush;
        if (FAILED(target->CreateSolidColorBrush(prepared->tint,brush.put()))) { success=false; break; }
        target->DrawTextLayout(D2D1::Point2F(drawX,prepared->y+drawY),prepared->layout.get(),brush.get(),D2D1_DRAW_TEXT_OPTIONS_NONE);
    }
    if (FAILED(target->EndDraw()) || !success) return false;
    bitmap.pixels.resize(static_cast<std::size_t>(bitmap.width)*bitmap.height);
    if (FAILED(surface->CopyPixels(nullptr,bitmap.width*4,static_cast<UINT>(bitmap.pixels.size()*4),
        reinterpret_cast<BYTE*>(bitmap.pixels.data())))) return false;
    if (hitBody) {
        // Layered windows ignore zero-alpha pixels. Use the same rounded hit area with or without glass.
        const float bodyWidth=static_cast<float>(bitmap.width),bodyHeight=static_cast<float>(bitmap.height),radius=bitmap.cornerRadius*pixelScale;
        for (unsigned y=0;y<bitmap.height;++y) for (unsigned x=0;x<bitmap.width;++x) {
            auto& pixel=bitmap.pixels[static_cast<std::size_t>(y)*bitmap.width+x];
            if ((pixel>>24)==0 && InsideRounded(static_cast<float>(x)+0.5f,static_cast<float>(y)+0.5f,bodyWidth,bodyHeight,radius)) pixel=0x01000000u;
        }
    }
    return true;
}
} // namespace lume::platform::windows
