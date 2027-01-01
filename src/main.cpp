#include "renderer.hpp"
#include "navigation.hpp"
#include "places.hpp"
#include "live_clouds.hpp"
#include <windows.h>
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include "wallpaper.hpp"
#include <thread>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <objbase.h>
#include <shellapi.h>
#include <chrono>
#include <ctime>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>
#include <locale>
#include <unordered_map>
#include <cctype>
#include <cfloat>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
static bool languageEnglish=false;
static const char* tr(const char* zh,const char* en){return languageEnglish?en:zh;}
static void loadLanguage(const fs::path& base){std::ifstream file(base/"language.txt");std::string lang;if(file>>lang)languageEnglish=lang=="en";}
static void saveLanguage(const fs::path& base){std::ofstream file(base/"language.txt");if(file)file<<(languageEnglish?"en":"zh");}

static double nowUTC() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
static std::tm calendar(double utc) {
    const std::time_t t = static_cast<std::time_t>(utc);
    std::tm out{}; gmtime_s(&out, &t); return out;
}
static std::string utcLabel(double utc) {
    auto tm = calendar(utc);
    char s[32]{};
    std::strftime(s, sizeof(s), "%Y-%m-%d %H:%M:%S UTC", &tm);
    return s;
}
static std::string stamp() {
    auto tm = calendar(nowUTC());
    char s[32]{}; std::strftime(s, sizeof(s), "%Y%m%d_%H%M%S", &tm);
    return s;
}
static fs::path exeFolder() {
    std::vector<wchar_t> p(32768);
    const DWORD n=GetModuleFileNameW(nullptr,p.data(),DWORD(p.size()));
    if(!n || n == p.size()) throw std::runtime_error("Cannot locate executable");
    return fs::path(std::wstring(p.data(),n)).parent_path();
}
// One desktop instance per Windows session, including all copies of Grafun Earth.
class InstanceGuard {
    HANDLE mutex_=nullptr,event_=nullptr;
    bool owned_=false;
public:
    explicit InstanceGuard(const wchar_t* mutexName=L"Local\\GrafunEarth.Instance.v1",const wchar_t* eventName=L"Local\\GrafunEarth.Activate.v1"){
        mutex_=CreateMutexW(nullptr,FALSE,mutexName);
        if(!mutex_)throw std::runtime_error("Cannot create instance mutex");
        const DWORD result=WaitForSingleObject(mutex_,0);
        owned_=result==WAIT_OBJECT_0||result==WAIT_ABANDONED;
        if(owned_)event_=CreateEventW(nullptr,FALSE,FALSE,eventName);
        else {HANDLE existing=OpenEventW(EVENT_MODIFY_STATE,FALSE,eventName);if(existing){SetEvent(existing);CloseHandle(existing);}}
    }
    InstanceGuard(const InstanceGuard&)=delete;
    InstanceGuard& operator=(const InstanceGuard&)=delete;
    ~InstanceGuard(){release();}
    bool owned()const{return owned_;}
    bool activationRequested()const{return event_&&WaitForSingleObject(event_,0)==WAIT_OBJECT_0;}
    void release(){
        if(event_){CloseHandle(event_);event_=nullptr;}
        if(mutex_){if(owned_)ReleaseMutex(mutex_);CloseHandle(mutex_);mutex_=nullptr;}
        owned_=false;
    }
};
static constexpr int restartNormal=42,restartWallpaper=43;
static bool launchRestart(const fs::path& base,bool wallpaper){
    const auto exe=base/L"GrafunEarth.exe";
    std::wstring command=L"\""+exe.wstring()+L"\"";
    if(wallpaper)command+=L" --restart-wallpaper";
    STARTUPINFOW startup{};startup.cb=sizeof(startup);
    PROCESS_INFORMATION process{};
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,base.c_str(),&startup,&process))return false;
    CloseHandle(process.hThread);CloseHandle(process.hProcess);return true;
}
struct Settings {
    double utc = nowUTC();
    bool live = false, animate = false, disk = true, channelKnee = true;
    bool inertialCamera = false;
    float timeSpeed = 600.0f, exposure = 0.50f, knee = 0.75f, manualEV=1.4f;
    CameraOptions camera;
    float bloomIntensity=0.04f;
    float cityLight=1.0f;
    bool showCities=true;
    bool cityScatter=true,cityMultiScatter=true,cityCloudLighting=true,clouds=true,aurora=true;
    bool liveClouds=true,cloudLiveActive=false,cloudRefresh=false,cloudFetching=false;
    std::time_t cloudReceived=0;std::string cloudStatus;
    float cloudSpeed=1.0f,auroraGain=1.0f;
    double cloudRotation=0.0;
    float galaxy = 1.0f, glow=1.0f, alpha=0.0875f, scale=1.0f;
    int wallpaperFps=30;bool wallpaperClock=true,clockPrefix=true,majorOnly=false,majorCityTime=false,majorCityOffset=false,surfaceClock=true;
    int clockMode=0,clockOffsetMinutes=480,clockCity=-1;
    int steps=32,cityDirections=31,sunSamples=12;
};
// City metadata is from the local Natural Earth dataset. Windows zone IDs
// use the machine's dynamic timezone rules (including daylight saving).
static bool majorCity(const CityLabel& c){return c.capital||c.world||c.population>=1000000;}
static int cityFontTier(const CityLabel& c,bool major){return major?0:std::clamp(c.level+1,1,3);}
static constexpr float cityFontScale[4]={1.0f,0.70f,0.55f,0.45f};
static std::wstring fromUtf8(const std::string& s){
    const int n=MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),nullptr,0);
    if(n<=0)return {};std::wstring w(size_t(n),L'\0');MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),w.data(),n);return w;
}
struct ZoneTime{std::tm tm{};int offset=0;bool valid=false;};
static ZoneTime fixedTime(std::time_t stamp,int minutes){
    ZoneTime r;auto shifted=stamp+minutes*60;r.valid=gmtime_s(&r.tm,&shifted)==0;r.offset=minutes;return r;
}
static ZoneTime localClockTime(std::time_t stamp){
    ZoneTime r;r.valid=localtime_s(&r.tm,&stamp)==0;if(r.valid){auto copy=r.tm;auto asUtc=_mkgmtime64(&copy);r.offset=int((asUtc-stamp)/60);}return r;
}
static ZoneTime cityClockTime(std::time_t stamp,const std::string& zone){
    if(zone.empty())return {};
    static const auto zones=[](){std::unordered_map<std::wstring,DYNAMIC_TIME_ZONE_INFORMATION> out;
        for(DWORD i=0;;++i){DYNAMIC_TIME_ZONE_INFORMATION z{};const auto state=EnumDynamicTimeZoneInformation(i,&z);if(state!=ERROR_SUCCESS)break;out.emplace(z.TimeZoneKeyName,z);}return out;}();
    // Reuse conversions for all labels in one simulated minute.
    static std::unordered_map<std::string,ZoneTime> cached;
    if(cached.size()>4096)cached.clear();
    const auto key=zone+"|"+std::to_string(stamp/60);
    const auto it=cached.find(key);if(it!=cached.end()){auto r=it->second;r.tm.tm_sec=int(stamp%60);return r;}
    ZoneTime result;std::tm utc{};if(gmtime_s(&utc,&stamp)!=0)return result;
    auto itz=zones.find(fromUtf8(zone));if(itz==zones.end())return result;
    SYSTEMTIME u{},l{};u.wYear=WORD(utc.tm_year+1900);u.wMonth=WORD(utc.tm_mon+1);u.wDay=WORD(utc.tm_mday);u.wHour=WORD(utc.tm_hour);u.wMinute=WORD(utc.tm_min);u.wSecond=WORD(utc.tm_sec);
    if(!SystemTimeToTzSpecificLocalTimeEx(&itz->second,&u,&l))return result;
    result.tm.tm_year=l.wYear-1900;result.tm.tm_mon=l.wMonth-1;result.tm.tm_mday=l.wDay;result.tm.tm_wday=l.wDayOfWeek;result.tm.tm_hour=l.wHour;result.tm.tm_min=l.wMinute;result.tm.tm_sec=l.wSecond;
    auto copy=result.tm;result.offset=int((_mkgmtime64(&copy)-stamp)/60);result.valid=true;cached[key]=result;return result;
}
static std::string offsetLabel(int minutes){
    const int a=std::abs(minutes);std::string out="UTC";out+=minutes<0?"-":"+";out+=std::to_string(a/60);
    if(a%60){char s[8]{};std::snprintf(s,sizeof(s),":%02d",a%60);out+=s;}return out;
}
static ZoneTime wallpaperClockTime(const Settings& settings,const std::vector<CityLabel>& cities,std::string& prefix){
    // Use the exact UTC time used by the atmosphere and map labels, including manual scrubbing.
    const auto stamp=static_cast<std::time_t>(settings.utc);
    ZoneTime zoned=localClockTime(stamp);
    if(!zoned.valid)zoned=fixedTime(stamp,0);
    prefix=offsetLabel(zoned.offset);
    if(settings.clockMode==1){zoned=fixedTime(stamp,settings.clockOffsetMinutes);prefix=offsetLabel(zoned.offset);}
    else if(settings.clockMode==2&&settings.clockCity>=0&&settings.clockCity<int(cities.size())){
        const auto& c=cities[settings.clockCity];auto t=cityClockTime(stamp,c.timeZone);
        if(t.valid){zoned=t;prefix=c.label(languageEnglish);}
    }
    return zoned;
}
static std::string relativeHours(int minutes){
    const int a=std::abs(minutes);
    std::string h=std::to_string(a/60);
    if(a%60){char fraction[8]{};std::snprintf(fraction,sizeof(fraction),"%02d",int(std::lround((a%60)*100.0/60.0)));std::string f=fraction;while(!f.empty()&&f.back()=='0')f.pop_back();h+="."+f;}
    return std::string("(")+(minutes<0?"-":minutes>0?"+":"")+h+"h)";
}
static std::string mapCityOffset(const CityLabel& c,bool enabled,double renderUtc,int referenceOffset){
    if(!enabled)return {};
    const auto t=cityClockTime(static_cast<std::time_t>(renderUtc),c.timeZone);
    return t.valid?relativeHours(t.offset-referenceOffset):std::string{};
}
static std::string mapCityTimeSuffix(const CityLabel& c,bool withTime,double renderUtc){
    if(withTime){const auto t=cityClockTime(static_cast<std::time_t>(renderUtc),c.timeZone);if(t.valid){char hhmm[12]{};std::snprintf(hhmm,sizeof(hhmm)," %02d:%02d",t.tm.tm_hour,t.tm.tm_min);return hhmm;}}
    return {};
}
static Frame frameOf(const nav::Camera& camera,const Settings& s) {
    Frame f{};
    f.eye=glm::vec4(glm::vec3(camera.position()),float(camera.orthographic()?-camera.orthoHalfHeight():std::tan(glm::radians(camera.fovY)*0.5)));
    f.forward=glm::vec4(glm::vec3(camera.forward()),s.cityLight);
    f.right=glm::vec4(glm::vec3(camera.right()),s.galaxy);
    f.up=glm::vec4(glm::vec3(camera.up()),s.glow);
    f.sun=glm::vec4(glm::vec3(nav::sunDirection(s.utc)),s.alpha);
    f.quality=glm::ivec4((s.cityScatter?1:0)|(s.clouds?0:2)|(s.cityScatter&&s.cityMultiScatter?4:0)|(s.clouds&&s.cityCloudLighting?8:0),(s.cityScatter?s.cityDirections:0),s.steps,s.disk?s.sunSamples:0);
    auto lunar=glm::vec4(glm::vec3(glm::normalize(nav::moonPosition(s.utc)-camera.position())),float(nav::moonIrradiance(s.utc)));
    std::memcpy(&f.pass,&lunar,sizeof(lunar));
    auto q=glm::normalize(glm::quat_cast(nav::skyBasis(s.utc)));
    f.skyRotation=glm::vec4(float(q.x),float(q.y),float(q.z),float(q.w));
    f.environment=glm::vec4(s.clouds&&!s.cloudLiveActive?float(glm::radians(std::remainder(s.cloudRotation,360.0))):0.0f,s.aurora?s.auroraGain:0.0f,float(std::remainder(s.utc*0.0004,6.283185307179586)),0.0f);
    return f;
}
static glm::vec4 displayOf(const Settings& s) {
    return glm::vec4(s.camera.automatic?s.exposure:s.manualEV,s.knee,s.channelKnee?1.0f:0.0f,s.bloomIntensity);
}
static void daylight(nav::Camera& c,double utc) {
    const auto sun=nav::sunDirection(utc);
    c.reset(glm::degrees(std::atan2(sun.x,sun.z))-28.0,
        glm::degrees(std::asin(sun.y))+12.0,14000);
}
static void section(const char* label){
    ImGui::Spacing();
    ImGui::SeparatorText(label);
}
static float halfWidth(){
    return std::max(1.0f,(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*0.5f);
}
static void timePanel(Settings& s,nav::Camera& camera) {
    const double oldUtc=s.utc;
    section(tr("时间控制","Time controls"));
    ImGui::TextColored(ImVec4(.60f,.82f,1,1),"%s",utcLabel(s.utc).c_str());
    if(ImGui::Checkbox(tr("实时 UTC","Live UTC"),&s.live)&&s.live)s.animate=false;
    if(ImGui::Checkbox(tr("时间流动","Animate time"),&s.animate)&&s.animate)s.live=false;
    if(s.animate){
        ImGui::TextDisabled(tr("时间流速","Time speed"));
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##speed",&s.timeSpeed,1.0f,86400.0f,"%.0fx",ImGuiSliderFlags_Logarithmic);
    }
    section(tr("日期与小时","Date and time"));
    auto tm=calendar(s.utc);
    int d[3]={tm.tm_year+1900,tm.tm_mon+1,tm.tm_mday};
    ImGui::TextDisabled(tr("年 / 月 / 日（UTC）","Year / month / day (UTC)"));
    ImGui::SetNextItemWidth(-1);
    if(ImGui::InputInt3("##date",d)){
        tm.tm_year=glm::clamp(d[0],1900,2100)-1900;
        tm.tm_mon=glm::clamp(d[1],1,12)-1;
        tm.tm_mday=glm::clamp(d[2],1,31);
        s.utc=double(_mkgmtime64(&tm));s.live=s.animate=false;
    }
    float hour=tm.tm_hour+tm.tm_min/60.0f+tm.tm_sec/3600.0f;
    ImGui::TextDisabled(tr("UTC 小时","UTC hour"));
    ImGui::SetNextItemWidth(-1);
    if(ImGui::SliderFloat("##utcHour",&hour,0.0f,23.9997f,"%.2f h")){
        s.utc=std::floor(s.utc/86400.0)*86400.0+hour*3600.0;s.live=s.animate=false;
    }
    if(ImGui::Button(tr("现在","Now"),ImVec2(-1,0))){s.utc=nowUTC();s.live=s.animate=false;}
    const float pair=halfWidth();
    if(ImGui::Button(tr("-1 小时","-1 hour"),ImVec2(pair,0))){s.utc-=3600;s.live=s.animate=false;}
    ImGui::SameLine();
    if(ImGui::Button(tr("+1 小时","+1 hour"),ImVec2(-1,0))){s.utc+=3600;s.live=s.animate=false;}
    if(s.inertialCamera)camera.rebaseInertial(oldUtc,s.utc);
}
static void cameraPanel(nav::Camera& c,Settings& s,bool fullscreen,bool& changeFullscreen,bool& startWallpaper,bool wallpaperActive,bool& hideController,const std::vector<CityLabel>& cities) {
    section(tr("移动模式","Navigation mode"));
    if(wallpaperActive){
        const char* movement[]={tr("地图模式","Map mode"),tr("地表视角","Surface view")};
        int view=c.surfaceView()?1:0;ImGui::SetNextItemWidth(-1);
        if(ImGui::Combo("##navigationMode",&view,movement,2))c.setSurfaceView(view==1);
    }else{
        const char* movement[]={tr("地图模式 (0)","Map mode (0)"),tr("自由飞行 (1)","Free flight (1)"),tr("飞船惯性 (2)","Spacecraft inertia (2)"),tr("飞机惯性 (3)","Aircraft inertia (3)")};
        int flightMode=c.flightMode();ImGui::SetNextItemWidth(-1);
        if(ImGui::Combo("##navigationMode",&flightMode,movement,4))c.setFlightMode(flightMode);
    }
    ImGui::BeginDisabled(c.surfaceView());
    ImGui::Checkbox(tr("惯性参考系（不跟随地球自转）","Inertial frame (Earth rotates)"),&s.inertialCamera);
    ImGui::EndDisabled();
    if(s.inertialCamera&&!c.surfaceView())ImGui::TextWrapped(tr("时间流动时相机相对宇宙保持固定，地球自行旋转。","As time advances, the camera stays fixed relative to space as Earth spins."));
    if(c.surfaceView()){
        ImGui::TextWrapped(tr("地表位置固定，拖动转动视角，滚轮调节高度。地平线始终对齐。","Fixed surface location. Drag to look around, scroll to change altitude. Horizon stays level."));
        if(ImGui::Button(tr("地平线归正","Level horizon"),ImVec2(-1,0)))c.level();
    }else if(c.freeFlight){
        float speed=float(c.speed);
        ImGui::TextDisabled(tr("飞行速度","Flight speed"));
        ImGui::SetNextItemWidth(-1);
        if(ImGui::SliderFloat("##flightSpeed",&speed,0.025f,32,"%.2fx",ImGuiSliderFlags_Logarithmic))c.speed=speed;
        ImGui::Text("%.3f / %.3f km/s",c.actualSpeed(),c.assignedSpeed());
        const float pair=halfWidth();
        if(ImGui::Button(tr("地平线归正","Level horizon"),ImVec2(pair,0)))c.level();
        ImGui::SameLine();
        if(ImGui::Button(tr("仅归正滚转","Level roll only"),ImVec2(-1,0)))c.upright();
        if(ImGui::Button(tr("停止飞行","Stop flight"),ImVec2(-1,0)))c.stop();
    }else{
        const char* projections[]={tr("透视投影","Perspective"),tr("正交投影","Orthographic")};int type=c.orthographicMap?1:0;
        ImGui::TextDisabled(tr("地图投影方式","Map projection"));ImGui::SetNextItemWidth(-1);
        if(ImGui::Combo("##projection",&type,projections,2))c.setOrthographic(type==1);
        if(ImGui::Button(tr("北向上","North up"),ImVec2(-1,0)))c.rectify();
    }
    ImGui::BeginDisabled(wallpaperActive);if(ImGui::Button(fullscreen?tr("退出全屏 [F11]","Exit fullscreen [F11]"):tr("全屏模式 [F11]","Fullscreen [F11]"),ImVec2(-1,0)))changeFullscreen=true;ImGui::EndDisabled();
    section(tr("桌面壁纸","Live wallpaper"));
    const int limits[]={30,60,180,0};int selected=0;for(int i=0;i<4;++i)if(s.wallpaperFps==limits[i])selected=i;
    const char* choices[]={"30 FPS","60 FPS","180 FPS",tr("无限制","Unlimited")};
    ImGui::SetNextItemWidth(-1);if(ImGui::Combo("##wallpaperFps",&selected,choices,4))s.wallpaperFps=limits[selected];
    ImGui::BeginDisabled(fullscreen);if(ImGui::Button(wallpaperActive?tr("退出动态桌面壁纸","Stop live wallpaper"):tr("启用动态桌面壁纸","Start live wallpaper"),ImVec2(-1,0)))startWallpaper=true;ImGui::EndDisabled();
    ImGui::Checkbox(tr("桌面时钟","Wallpaper clock"),&s.wallpaperClock);
    ImGui::Checkbox(tr("地表太阳时","Surface solar time"),&s.surfaceClock);
    if(s.wallpaperClock){
        ImGui::Checkbox(tr("显示时区或城市前缀","Show zone or city prefix"),&s.clockPrefix);
        const char* modes[]={tr("系统当地时间","System local time"),tr("指定 UTC 时区","Choose UTC zone"),tr("选择城市","Choose city")};
        ImGui::SetNextItemWidth(-1);ImGui::Combo("##clockMode",&s.clockMode,modes,3);
        if(s.clockMode==1){std::string zone=offsetLabel(s.clockOffsetMinutes);if(ImGui::BeginCombo("##utcZone",zone.c_str())){
            for(int m=-720;m<=840;m+=15){auto name=offsetLabel(m);if(ImGui::Selectable(name.c_str(),s.clockOffsetMinutes==m))s.clockOffsetMinutes=m;}ImGui::EndCombo();}}
        if(s.clockMode==2){
            if(s.clockCity<0||s.clockCity>=int(cities.size())||cities[s.clockCity].timeZone.empty()){
                for(int i=0;i<int(cities.size());++i)if(cities[i].englishName=="Beijing"&&!cities[i].timeZone.empty()){s.clockCity=i;break;}
            }
            static char citySearch[96]{};auto current=s.clockCity>=0&&s.clockCity<int(cities.size())?cities[s.clockCity].label(languageEnglish):std::string(tr("选择","Select"));
            if(ImGui::BeginCombo("##clockCity",current.c_str())){
                ImGui::InputTextWithHint("##citySearch",tr("搜索城市 / English","Search city / English"),citySearch,sizeof(citySearch));
                auto lower=[](std::string v){for(char& x:v)if(static_cast<unsigned char>(x)<128)x=char(std::tolower(static_cast<unsigned char>(x)));return v;};
                auto needle=lower(citySearch);
                for(int i=0;i<int(cities.size());++i){const auto& c=cities[i];if(!majorCity(c)||c.timeZone.empty())continue;auto name=c.label(languageEnglish);
                    if(!needle.empty()&&lower(c.name).find(needle)==std::string::npos&&lower(c.englishName).find(needle)==std::string::npos)continue;
                    ImGui::PushID(i);if(ImGui::Selectable(name.c_str(),s.clockCity==i))s.clockCity=i;ImGui::PopID();}
                ImGui::EndCombo();
            }
        }
    }
    ImGui::TextWrapped(tr("右侧设置窗可独立最小化；桌面空白处左键或中键拖动，滚轮在指针位置缩放；图标正常使用。Ctrl+Alt+U 切换设置，Ctrl+Alt+F11 退出。","Minimize the right-hand controls. Left-drag or middle-drag the desktop background; scroll to zoom at the cursor. Icons remain usable. Ctrl+Alt+U toggles settings, Ctrl+Alt+F11 exits."));
    if(wallpaperActive&&ImGui::Button(tr("关闭设置界面（保留壁纸）","Hide settings (keep wallpaper)"),ImVec2(-1,0)))hideController=true;

    section(tr("位置","Location"));
    ImGui::TextDisabled(tr("目标经度 / 纬度","Target longitude / latitude"));
    static float coord[2]={110.0f,24.0f};
    ImGui::SetNextItemWidth(-1);
    ImGui::InputFloat2("##location",coord,"%.4f");
    if(ImGui::Button(tr("前往经纬度","Go to coordinates"),ImVec2(-1,0))){
        const double lon=glm::clamp(double(coord[0]),-180.0,180.0),lat=glm::clamp(double(coord[1]),-90.0,90.0);
        if(c.surfaceView())c.setSurfaceLocation(lon,lat);else c.reset(lon,lat,c.altitude());
    }
    float h=float(c.altitude());
    ImGui::TextDisabled(tr("海拔高度","Altitude"));
    ImGui::SetNextItemWidth(-1);
    if(ImGui::SliderFloat("##altitude",&h,float(nav::minHeightKm),float(c.surfaceView()?nav::Camera::surfaceMaxHeightKm:nav::maxHeightKm),"%.3f km",ImGuiSliderFlags_Logarithmic))c.setAltitude(h);
    ImGui::Checkbox(tr("显示地名（城市 / 城镇 / 村庄）","Place names (all levels)"),&s.showCities);
    if(s.showCities){ImGui::Checkbox(tr("仅显示主要城市","Major cities only"),&s.majorOnly);ImGui::Checkbox(tr("主要城市当地时间","Major city local times"),&s.majorCityTime);if(s.majorCityTime){ImGui::Indent();ImGui::Checkbox(tr("显示相对时差","Show relative time difference"),&s.majorCityOffset);ImGui::Unindent();}}
    if(s.showCities)ImGui::TextDisabled(tr("地名数据：GeoNames · CC BY 4.0","Place names: GeoNames · CC BY 4.0"));

    section(tr("快速定位","Quick navigation"));
    const float pair=halfWidth();
    if(ImGui::Button(tr("日照面","Day side"),ImVec2(pair,0))){if(c.surfaceView()){const auto sun=nav::sunDirection(s.utc);c.setSurfaceLocation(glm::degrees(std::atan2(sun.x,sun.z)),glm::degrees(std::asin(sun.y)));}else daylight(c,s.utc);}
    ImGui::SameLine();
    if(ImGui::Button(tr("夜晚面","Night side"),ImVec2(-1,0))){
        auto anti=-nav::sunDirection(s.utc);
        const double lon=glm::degrees(std::atan2(anti.x,anti.z)),lat=glm::degrees(std::asin(anti.y));if(c.surfaceView())c.setSurfaceLocation(lon,lat);else c.reset(lon,lat,14000);
    }
    if(ImGui::Button(tr("亚洲","Asia"),ImVec2(pair,0))){if(c.surfaceView())c.setSurfaceLocation(110,24);else c.reset(110,24,14000);}
    ImGui::SameLine();
    if(ImGui::Button(tr("地表平视","Surface horizon"),ImVec2(-1,0))){if(wallpaperActive)c.setSurfaceView(true);c.setAltitude(0.1);c.level();}
    if(ImGui::Button(tr("看向太阳","Look at Sun"),ImVec2(pair,0))){if(wallpaperActive)c.setSurfaceView(true);c.look(nav::sunDirection(s.utc));}
    ImGui::SameLine();
    if(ImGui::Button(tr("看向月球","Look at Moon"),ImVec2(-1,0))){if(wallpaperActive)c.setSurfaceView(true);c.look(nav::moonPosition(s.utc)-c.position());}

    if(ImGui::CollapsingHeader(tr("快捷键帮助","Keyboard shortcuts"))){
        if(wallpaperActive)ImGui::TextWrapped(tr("0：地图。1：地表视角。地表拖动转头，滚轮升降，End 归正地平线。不支持自由飞行。Ctrl+Alt+U 显示设置。","0: map. 1: surface view. Drag to look, wheel to change height, End to level the horizon. No free flight. Ctrl+Alt+U shows settings."));
        else
        ImGui::TextWrapped(tr("拖动：旋转地球 / 自由视角。滚轮：缩放 / 速度。WASD、R/F：移动。Q/E：滚转。Shift：加速。0–3：切换模式。End：归正。X：停止。U / H：隐藏或显示界面。F11：切换全屏。","Drag: rotate globe / free view. Wheel: zoom / speed. WASD, R/F: move. Q/E: roll. Shift: boost. 0–3: modes. End: level. X: stop. U/H: toggle UI. F11: fullscreen."));
    }
}
static void environmentPanel(Settings& s){
    section(tr("云层","Clouds"));ImGui::Checkbox(tr("显示全球云层","Show global clouds"),&s.clouds);
    ImGui::Checkbox(tr("城市灯光照亮云层","City lights illuminate clouds"),&s.cityCloudLighting);
    ImGui::TextWrapped(tr("使用全球缓存的城市光辐照度，随昼夜变化。","Cached global city irradiance, modulated by local twilight."));
    ImGui::Checkbox(tr("自动更新实时云图（8K）","Auto-update live cloud map (8K)"),&s.liveClouds);
    if(s.liveClouds){
        ImGui::TextWrapped("%s",s.cloudLiveActive?tr("正在使用准实时卫星云图","Using near-real-time satellite cloud map"):tr("备用：NASA 历史云图","Fallback: NASA historical cloud map"));
        if(s.cloudFetching)ImGui::TextDisabled("%s",tr("正在后台检查云图…","Checking cloud map in background..."));
        else if(!s.cloudStatus.empty())ImGui::TextWrapped("%s",s.cloudStatus.c_str());
        if(s.cloudReceived>0)ImGui::TextWrapped("%s %s",tr("最近获取：","Last received:"),utcLabel(double(s.cloudReceived)).c_str());
        ImGui::BeginDisabled(s.cloudFetching);if(ImGui::Button(tr("立即检查云图","Check for cloud update"),ImVec2(-1,0)))s.cloudRefresh=true;ImGui::EndDisabled();
        ImGui::TextWrapped("%s",tr("每30分钟检查；云图源每3小时发布。极区采用镜像补全，可能存在缺测。","Checks every 30 minutes; provider publishes every 3 hours. Polar gaps are mirrored; missing data may occur."));
        ImGui::TextWrapped("Contains modified EUMETSAT data\nLive Cloud Maps (matteason)");
    }
    ImGui::BeginDisabled(s.cloudLiveActive);
    ImGui::TextDisabled(tr("云层绕极轴流速（度/小时）","Cloud rotation speed (deg/hour)"));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##cloudspeed",&s.cloudSpeed,-360.0f,360.0f,"%.2f deg/h");
    ImGui::TextWrapped(tr("正值向东，负值向西；0 为静止。时间加速时云层同步加速。","Positive east, negative west; zero stops. Time acceleration also accelerates clouds."));
    if(ImGui::Button(tr("重置云层位置","Reset cloud rotation"),ImVec2(-1,0)))s.cloudRotation=0.0;
    ImGui::EndDisabled();
    section(tr("极光","Aurora"));
    ImGui::Checkbox(tr("显示南北极光","Show polar aurora"),&s.aurora);
    if(s.aurora){
        ImGui::TextDisabled(tr("极光亮度","Aurora intensity"));
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##auroraGain",&s.auroraGain,0.0f,100.0f,"%.2fx",ImGuiSliderFlags_Logarithmic);
    }
    ImGui::TextDisabled(tr("城市夜光强度","City-light intensity"));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##citylight",&s.cityLight,0.0f,10.0f,"%.2fx");
    ImGui::Checkbox(tr("城市夜光大气散射","City-light scattering"),&s.cityScatter);
    if(s.cityScatter){
        ImGui::Checkbox(tr("城市多次散射（平行光近似）","City multiple scattering (parallel-light approximation)"),&s.cityMultiScatter);
        ImGui::TextDisabled(tr("每步地球 Alpha 采样","Earth alpha samples per step"));
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderInt("##cityDirections",&s.cityDirections,4,128,tr("%d 点","%d samples"));
    }
    ImGui::TextWrapped(tr("使用真实夜景 Alpha，模拟城市灯光在大气中的散射。","Use satellite night-light alpha for atmospheric city-light scattering."));
    section(tr("海洋","Ocean"));
    ImGui::TextDisabled(tr("GGX 海面粗糙度","GGX ocean roughness"));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##alpha",&s.alpha,0.003f,0.15f,"%.4f",ImGuiSliderFlags_Logarithmic);
    section(tr("星空和气辉","Stars and airglow"));
    ImGui::TextDisabled(tr("银河可视增益","Milky Way gain"));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##galaxy",&s.galaxy,0.0f,1000000.0f,"%.0fx",ImGuiSliderFlags_Logarithmic);
    ImGui::TextDisabled(tr("气辉增益","Airglow gain"));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##glow",&s.glow,0.0f,100000.0f,"%.0fx",ImGuiSliderFlags_Logarithmic);
    const float pair=halfWidth();
    if(ImGui::Button(tr("物理标定","Physical calibration"),ImVec2(pair,0))){s.galaxy=1.0f;s.glow=1.0f;}
    ImGui::SameLine();
    if(ImGui::Button(tr("银河预览","Milky Way preview"),ImVec2(-1,0))){s.galaxy=220000.0f;s.glow=4000.0f;}
}
static void qualityPanel(Settings& s) {
    section(tr("实时渲染","Realtime rendering"));
    ImGui::TextDisabled(tr("屏幕渲染比例","Render scale"));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##scale",&s.scale,0.25f,1.0f,"%.2fx");
    section(tr("大气 LUT","Atmosphere LUT"));
    ImGui::Checkbox(tr("仅更新视野内动态 LUT","Update visible LUT only"),&s.camera.skyCull);
    ImGui::TextDisabled(tr("路径积分步数（大气 / 城市共用）","Integration steps (air / cities)"));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderInt("##steps",&s.steps,8,128,tr("%d 步","%d steps"));
    const unsigned widths[]={64,128,256,384,512,768,1024};
    const unsigned rows[]={32,48,64,96,128,192,256};
    auto choose=[](const char* label,uint32_t& val,const unsigned* values,int n){
        char preview[24];std::snprintf(preview,sizeof(preview),"%u",val);
        ImGui::SetNextItemWidth(-1);
        if(ImGui::BeginCombo(label,preview)){
            for(int i=0;i<n;i++){char item[24];std::snprintf(item,sizeof(item),"%u",values[i]);
                if(ImGui::Selectable(item,val==values[i]))val=values[i];}
            ImGui::EndCombo();
        }
    };
    ImGui::TextDisabled(tr("方位角采样点","Azimuth samples"));choose("##azimuth",s.camera.skyWidth,widths,7);
    ImGui::TextDisabled(tr("天顶角采样点","Zenith samples"));choose("##zenith",s.camera.skyRows,rows,7);
    ImGui::TextDisabled("%u directions / band",s.camera.skyWidth*s.camera.skyRows);
    if(ImGui::Button(tr("恢复默认 LUT","Reset LUT defaults"),ImVec2(-1,0))){s.camera.skyWidth=256;s.camera.skyRows=96;s.steps=20;}
    section(tr("光源积分","Light source integration"));
    ImGui::Checkbox(tr("太阳圆盘积分","Solar disk integration"),&s.disk);
    if(s.disk){
        ImGui::TextDisabled(tr("太阳圆盘采样","Solar disk samples"));
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderInt("##sunSamples",&s.sunSamples,1,128,tr("%d 点","%d samples"));
    }

}
static void photoPanel(nav::Camera& c,Settings& s){
    section(tr("镜头","Lens"));
    if(c.orthographic()){
        float viewHeight=float(c.orthoHalfHeight()*2.0);
        ImGui::TextDisabled(tr("正交视野高度","Orthographic view height"));
        ImGui::SetNextItemWidth(-1);
        if(ImGui::SliderFloat("##orthoheight",&viewHeight,0.02f,400000.0f,"%.3f km",ImGuiSliderFlags_Logarithmic))c.setOrthoHalfHeight(viewHeight*0.5);
        ImGui::TextDisabled(tr("正交缩放与 FOV、海拔独立","Orthographic zoom is independent of FOV / altitude"));
    }else{
        float fov=float(c.fovY);
        ImGui::TextDisabled(tr("垂直视野 FOV","Vertical FOV"));
        ImGui::SetNextItemWidth(-1);
        if(ImGui::SliderFloat("##fov",&fov,25.0f,100.0f,"%.0f deg"))c.fovY=fov;
    }
    section(tr("曝光","Exposure"));
    ImGui::Checkbox(tr("自动曝光","Auto exposure"),&s.camera.automatic);
    if(s.camera.automatic){
        ImGui::Checkbox(tr("宽测光范围","Wide metering range"),&s.camera.wide);
        ImGui::Checkbox(tr("太空地球优先测光","Earth-priority metering in space"),&s.camera.planetMeter);
        ImGui::TextDisabled(tr("曝光补偿","Exposure compensation"));
        ImGui::SetNextItemWidth(-1);ImGui::SliderFloat("##exposure",&s.exposure,-10,10,"%+.2f EV");
        ImGui::TextDisabled(tr("曝光适应权重","Exposure adaptation"));
        ImGui::SetNextItemWidth(-1);ImGui::SliderFloat("##adaptation",&s.camera.adaptation,0.01f,1.0f,"%.2f");
    }else{
        ImGui::TextDisabled(tr("手动曝光","Manual exposure"));
        ImGui::SetNextItemWidth(-1);ImGui::SliderFloat("##manual",&s.manualEV,-8.0f,32.0f,"%.2f EV");
    }
}
static void postPanel(Settings& s){
    section(tr("色调映射","Tone mapping"));
    const char* modes[]={"Filmic","ACES","AgX",tr("HDR (线性预览)","HDR (linear preview)"),"Digital Camera / Knee"};
    ImGui::SetNextItemWidth(-1);
    ImGui::Combo("##toneMapping",&s.camera.viewMode,modes,5);
    if(s.camera.viewMode==4){
        ImGui::TextDisabled(tr("高光 Knee","Highlight Knee"));
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##knee",&s.knee,0,1,"%.2f");
        ImGui::Checkbox(tr("逐通道 Knee","Per-channel Knee"),&s.channelKnee);
    }
    section(tr("镜头效果","Lens effects"));
    ImGui::Checkbox(tr("泛光 Bloom","Bloom"),&s.camera.bloom);
    if(s.camera.bloom){
        ImGui::TextDisabled(tr("泛光强度 / 扩散","Bloom strength / scatter"));
        ImGui::SetNextItemWidth(-1);ImGui::SliderFloat("##bloom",&s.bloomIntensity,0.0f,0.3f,tr("强度 %.2f","Strength %.2f"));
        ImGui::SetNextItemWidth(-1);ImGui::SliderFloat("##scatter",&s.camera.scatter,0,1,tr("扩散 %.2f","Scatter %.2f"));
    }
    ImGui::Checkbox(tr("日月镜头光晕","Sun and moon lens halos"),&s.camera.lens);
    if(s.camera.lens){
        ImGui::TextDisabled(tr("光晕强度","Halo strength"));
        ImGui::SetNextItemWidth(-1);ImGui::SliderFloat("##lens",&s.camera.lensStrength,0,2,"%.2f");
    }
}
static int headless(const fs::path& base,const std::vector<std::wstring>& args) {
    nav::Camera camera; camera.fovY=90.0; Settings s;
    fs::path out=base/"renders"/"test.png";
    int width=960,height=600,frames=1;bool moving=false,rotateView=false,wallpaperReadbackTest=false;
    int spp=0,ptDepth=5,ptDirections=2,ptSteps=32,ptSunSamples=2;bool compare=false;int probeBatches=0;
    double lon=110,lat=24,alt=3123.822,orthoHeight=0.0; bool autoDay=true,level=false,lookSun=false,lookMoon=false,orthographic=false;
    for(size_t i=1;i<args.size();i++) {
        auto a=args[i];
        auto value=[&]()->const std::wstring& { if(++i>=args.size()) throw std::runtime_error("Missing CLI value"); return args[i]; };
        if(a==L"--render") out=value();
        else if(a==L"--spp") spp=std::clamp(std::stoi(value()),1,4096);
        else if(a==L"--pt-depth") ptDepth=std::clamp(std::stoi(value()),1,12);
        else if(a==L"--pt-directions"||a==L"--pt-split") ptDirections=std::clamp(std::stoi(value()),1,1024);
        else if(a==L"--compare") compare=true;
        else if(a==L"--probe-batches") probeBatches=std::clamp(std::stoi(value()),1,1000);
        else if(a==L"--pt-steps") ptSteps=std::clamp(std::stoi(value()),8,128);
        else if(a==L"--pt-sun-samples") ptSunSamples=std::clamp(std::stoi(value()),1,32);
        else if(a==L"--width") width=std::stoi(value());
        else if(a==L"--height") height=std::stoi(value());
        else if(a==L"--frames") frames=std::stoi(value());
        else if(a==L"--utc") s.utc=std::stod(value());
        else if(a==L"--lon") {lon=std::stod(value());autoDay=false;}
        else if(a==L"--lat") {lat=std::stod(value());autoDay=false;}
        else if(a==L"--alt") {alt=std::stod(value());autoDay=false;}
        else if(a==L"--level") {level=true;autoDay=false;}
        else if(a==L"--orthographic")orthographic=true;
        else if(a==L"--ortho-height"){orthoHeight=std::stod(value());orthographic=true;}
        else if(a==L"--fov")camera.fovY=std::clamp(std::stod(value()),10.0,110.0);
        else if(a==L"--look-sun")lookSun=true;
        else if(a==L"--look-moon")lookMoon=true;
        else if(a==L"--moving") moving=true;
        else if(a==L"--wallpaper-readback-test")wallpaperReadbackTest=true;
        else if(a==L"--inertial-camera")s.inertialCamera=true;
        else if(a==L"--rotate-view") rotateView=true;
        else if(a==L"--full-sky-lut") s.camera.skyCull=false;
        else if(a==L"--steps") s.steps=std::stoi(value());
        else if(a==L"--lut-width")s.camera.skyWidth=uint32_t(std::clamp(std::stoi(value()),64,1024));
        else if(a==L"--lut-rows")s.camera.skyRows=uint32_t(std::clamp(std::stoi(value()),32,256));
        else if(a==L"--city-samples")s.cityDirections=std::clamp(std::stoi(value()),4,128);
        else if(a==L"--ev"){s.camera.automatic=false;s.manualEV=std::stof(value());}
        else if(a==L"--auto")s.camera.automatic=true;
        else if(a==L"--compensation")s.exposure=std::stof(value());
        else if(a==L"--tone") {
            auto mode=value();
            if(mode==L"filmic")s.camera.viewMode=0;
            else if(mode==L"aces")s.camera.viewMode=1;
            else if(mode==L"agx")s.camera.viewMode=2;
            else if(mode==L"hdr")s.camera.viewMode=3;
            else if(mode==L"knee")s.camera.viewMode=4;
            else throw std::runtime_error("Unknown tone mapping mode");
        }
        else if(a==L"--wide")s.camera.wide=true;
        else if(a==L"--full-meter")s.camera.planetMeter=false;
        else if(a==L"--city-scatter")s.cityScatter=true;
        else if(a==L"--no-city-scatter")s.cityScatter=false;
        else if(a==L"--city-multi-scatter")s.cityMultiScatter=true;
        else if(a==L"--no-city-multi-scatter")s.cityMultiScatter=false;
        else if(a==L"--city-cloud-lighting")s.cityCloudLighting=true;
        else if(a==L"--no-city-cloud-lighting")s.cityCloudLighting=false;
        else if(a==L"--no-clouds")s.clouds=false;
        else if(a==L"--cloud-speed")s.cloudSpeed=std::clamp(std::stof(value()),-360.0f,360.0f);
        else if(a==L"--cloud-rotation")s.cloudRotation=std::stod(value());
        else if(a==L"--aurora")s.auroraGain=std::clamp(std::stof(value()),0.0f,100.0f);
        else if(a==L"--no-aurora")s.aurora=false;
        else if(a==L"--city-light")s.cityLight=std::clamp(std::stof(value()),0.0f,10.0f);
        else if(a==L"--no-bloom")s.camera.bloom=false;
        else if(a==L"--no-lens")s.camera.lens=false;
        else if(a==L"--sun-samples")s.sunSamples=std::clamp(std::stoi(value()),1,128);
        else if(a==L"--parallel") s.disk=false;
        else if(a==L"--galaxy") s.galaxy=std::stof(value());
        else if(a==L"--airglow") s.glow=std::stof(value());
        else throw std::runtime_error("Unrecognized option");
    }
    width=glm::clamp(width,16,7680);height=glm::clamp(height,16,4320);
    s.steps=glm::clamp(s.steps,8,128);frames=glm::clamp(frames,1,1000);
    if(autoDay){daylight(camera,s.utc);camera.setAltitude(alt);} else camera.reset(lon,lat,alt);
    camera.setOrthographic(orthographic);
    if(orthoHeight>0.0)camera.setOrthoHalfHeight(orthoHeight*0.5);
    if(level) camera.level();
    if(lookSun)camera.look(nav::sunDirection(s.utc));
    if(lookMoon)camera.look(nav::moonPosition(s.utc)-camera.position());
    Renderer r; r.init(base,nullptr); r.target(width,height);
    auto f=frameOf(camera,s);
    if(spp>0){
        auto start=Clock::now();
        fs::create_directories(fs::absolute(out).parent_path());
        std::ofstream progress(out.wstring()+L".progress.txt");
        progress<<r.name<<"\n"<<width<<"x"<<height<<", "<<spp<<" SPP, depth "<<ptDepth<<", steps "<<ptSteps<<"\n"<<std::flush;
        if(compare){
            CameraOptions reference=s.camera;reference.lens=false;reference.adaptation=1.0f;
            r.render(f,displayOf(s),true,{},reference);
            auto lut=out.parent_path()/(out.stem().wstring()+L"_LUT.png");r.save(lut,false);
            if(s.camera.automatic){s.manualEV=r.meteredEV(s.exposure);s.camera.automatic=false;}
        }
        if(probeBatches>0){
            uint32_t cursor=0,total=r.traceTileCount(ptDirections); double worst=0;
            for(int i=0;i<probeBatches && cursor<total;i++){
                auto tick=Clock::now();cursor=r.traceBatch(f,0,ptDepth,ptDirections,ptSteps,s.disk?ptSunSamples:0,cursor,16.0);
                double ms=std::chrono::duration<double,std::milli>(Clock::now()-tick).count();worst=std::max(ms,worst);
                progress<<"Batch "<<i+1<<": "<<cursor<<"/"<<total<<" tiles; "<<ms<<" ms\n"<<std::flush;
            }
            progress<<"Probe stopped before full sample. Longest batch: "<<worst<<" ms\n"<<std::flush;return 0;
        }
        for(int i=0;i<spp;i++){
            r.traceSample(f,uint32_t(i),ptDepth,ptDirections,ptSteps,s.disk?ptSunSamples:0);
            double seconds=std::chrono::duration<double>(Clock::now()-start).count();
            progress<<i+1<<"/"<<spp<<" SPP, "<<seconds<<" s elapsed, "<<seconds*(spp-i-1)/(i+1)<<" s remaining\n"<<std::flush;
        }
        CameraOptions post=s.camera;post.lens=false;post.adaptation=1.0f;
        r.render(f,displayOf(s),true,{},post,true);
        r.save(out,out.extension()==L".hdr");
        progress<<"Saved: "<<out.u8string()<<"\n"<<std::flush;
        return 0;
    }
    r.render(f,displayOf(s),true,{},s.camera); // warm up
    if(wallpaperReadbackTest){
        std::vector<uint32_t> pixels;auto t=Clock::now();
        for(int i=0;i<8;++i)r.readWallpaper(pixels);
        const double readbackMs=std::chrono::duration<double,std::milli>(Clock::now()-t).count()/8.0;
        if(pixels.size()!=size_t(width)*height||pixels.empty()||std::any_of(pixels.begin(),pixels.end(),[](uint32_t p){return (p>>24)!=255u;}))
            throw std::runtime_error("Wallpaper SDR readback failed");
        fs::create_directories(fs::absolute(out).parent_path());
        std::ofstream raw(out.wstring()+L".bgra",std::ios::binary);raw.write(reinterpret_cast<const char*>(pixels.data()),pixels.size()*sizeof(uint32_t));
        std::ofstream timing(out.wstring()+L".readback.txt");timing<<"BGRA readback "<<readbackMs<<" ms average, "<<pixels.size()<<" pixels\n";
    }
    auto start=Clock::now();
    for(int i=0;i<frames;i++){if(moving){const double oldUtc=s.utc;s.utc+=60.0;if(s.inertialCamera)camera.rebaseInertial(oldUtc,s.utc);s.cloudRotation=std::remainder(s.cloudRotation+s.cloudSpeed/60.0,360.0);}if(rotateView){auto d=glm::angleAxis(glm::radians(13.0),camera.up())*camera.forward();camera.look(d);}if(moving||rotateView)f=frameOf(camera,s);r.render(f,displayOf(s),true,{},s.camera);}
    double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count()/frames;
    r.save(out,out.extension()==L".hdr");
    std::ofstream log(out.wstring()+L".txt");
    log << r.name<<"\n"<<width<<"x"<<height<<", "<<s.camera.skyWidth<<"x"<<s.camera.skyRows<<" per LUT band, "<<s.steps<<" steps, "<<s.cityDirections<<" city directions, "<<(s.disk?s.sunSamples:0)<<" sun disk samples, "<<frames<<" frames, "<<ms<<" ms avg, LUT "<<(moving?"refreshed":"cached")<<"\n"
        <<utcLabel(s.utc)<<"\n";
    return 0;
}
static std::vector<CityLabel> loadCities(const fs::path& base) {
    std::vector<CityLabel> result;
    std::unordered_map<std::string,std::string> tz;{std::ifstream f(base/"assets"/"city_timezones.tsv");std::string row;while(std::getline(f,row)){if(!row.empty()&&row.back()=='\r')row.pop_back();auto a=row.find('\t'),b=row.find('\t',a+1);if(a!=std::string::npos&&b!=std::string::npos)tz[row.substr(0,b)]=row.substr(b+1);}}
    std::ifstream file(base/"assets"/"cities.tsv");
    std::string line;
    while(std::getline(file,line)){
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        double lon,lat; CityLabel c{};
        if(!(row>>lon>>lat>>c.population>>c.capital>>c.world)) continue;
        std::getline(row>>std::ws,c.name);
        auto sep=c.name.find('\t');if(sep!=std::string::npos){c.englishName=c.name.substr(sep+1);c.name.resize(sep);}
        if(c.name.empty()) continue;
        const auto a=line.find('\t'),b=line.find('\t',a+1);if(a!=std::string::npos&&b!=std::string::npos){auto found=tz.find(line.substr(0,b));if(found!=tz.end())c.timeZone=found->second;}
        lon=glm::radians(lon);lat=glm::radians(lat);
        c.n={std::sin(lon)*std::cos(lat),std::sin(lat),std::cos(lon)*std::cos(lat)};
        result.push_back(std::move(c));
    }
    return result;
}
static void drawCities(const std::vector<CityLabel>& cities,PlaceIndex& places,const nav::Camera& camera,ImVec2 top,ImVec2 extent,const Settings& settings){
    const auto eye=camera.position(),front=camera.forward(),right=camera.right(),up=camera.up();
    const bool ortho=camera.orthographic();
    const double focal=extent.y/(2.0*(ortho?camera.orthoHalfHeight():std::tan(glm::radians(camera.fovY)*0.5)));
    const double radius=nav::radiusKm;
    const double altitude=camera.altitude();
    const int minPop=altitude>16000?2000000:altitude>6000?500000:altitude>1800?100000:altitude>500?25000:0;
    auto* draw=ImGui::GetWindowDrawList();
    draw->PushClipRect(top,ImVec2(top.x+extent.x,top.y+extent.y),true);
    struct Box{float l,t,r,b;};std::vector<Box> accepted;
    accepted.reserve(128);
    std::string clockPrefix;const int referenceOffset=settings.majorCityTime&&settings.majorCityOffset?wallpaperClockTime(settings,cities,clockPrefix).offset:0;
    auto add=[&](const CityLabel& c,bool baseCity){
        if(accepted.size()>=120)return;
        const bool major=baseCity&&majorCity(c);if(settings.majorOnly&&!major)return;
        if(baseCity && c.population<minPop && !c.capital && !c.world)return;
        // Exact tangent-plane test: back-side cities cannot show through Earth.
        if(glm::dot(c.n,eye)<=(ortho?0.0:radius))return;
        const auto v=c.n*radius-eye;
        double z=ortho?1.0:glm::dot(v,front);if(z<=0.0)return;
        float x=float(top.x+extent.x*0.5+focal*glm::dot(v,right)/z);
        float y=float(top.y+extent.y*0.5-focal*glm::dot(v,up)/z);
        if(x<top.x||x>top.x+extent.x||y<top.y||y>top.y+extent.y)return;
        const auto& label=c.label(languageEnglish);
        const auto localTime=mapCityTimeSuffix(c,major&&settings.majorCityTime,settings.utc);
        const auto delta=mapCityOffset(c,!localTime.empty()&&settings.majorCityOffset,settings.utc,referenceOffset);
        const int tier=cityFontTier(c,major);
        ImFont* font=ImGui::GetFont();const float px=ImGui::GetFontSize()*cityFontScale[tier];
        ImVec2 sz=font->CalcTextSizeA(px,FLT_MAX,0.0f,label.c_str());
        const float nameWidth=sz.x;
        const float timePx=ImGui::GetFontSize()*cityFontScale[std::min(tier+1,3)];
        ImVec2 timeSize{};
        if(!localTime.empty()){timeSize=font->CalcTextSizeA(timePx,FLT_MAX,0.0f,localTime.c_str());sz.x+=timeSize.x;}
        const ImVec2 deltaSize=delta.empty()?ImVec2(0,0):font->CalcTextSizeA(timePx,FLT_MAX,0.0f,delta.c_str());
        const float deltaY=y+sz.y*0.5f+2,deltaX=x+7+(nameWidth-deltaSize.x)*0.5f;
        Box box{delta.empty()?x-5:std::min(x-5,deltaX-3),y-sz.y*0.5f-2,std::max(x+sz.x+12,deltaX+deltaSize.x+5),delta.empty()?y+sz.y*0.5f+3:deltaY+deltaSize.y+3};
        if(box.l<top.x||box.r>top.x+extent.x||box.t<top.y||box.b>top.y+extent.y)return;
        bool collision=false;
        for(auto b:accepted)if(box.l<b.r&&box.r>b.l&&box.t<b.b&&box.b>b.t){collision=true;break;}
        if(collision)return;
        accepted.push_back(box);
        ImU32 point=IM_COL32(255,255,255,255);
        float rad=3.0f*cityFontScale[tier];
        draw->AddCircleFilled(ImVec2(x,y),rad+1.4f,IM_COL32(0,0,0,220));
        draw->AddCircleFilled(ImVec2(x,y),rad,point);
        draw->AddText(font,px,ImVec2(x+8,y-sz.y*0.5f+1),IM_COL32(0,0,0,230),label.c_str());
        draw->AddText(font,px,ImVec2(x+7,y-sz.y*0.5f),IM_COL32(255,255,255,255),label.c_str());
        if(!localTime.empty()){
            draw->AddText(font,timePx,ImVec2(x+8+nameWidth,y-timeSize.y*0.5f+1),IM_COL32(0,0,0,230),localTime.c_str());
            draw->AddText(font,timePx,ImVec2(x+7+nameWidth,y-timeSize.y*0.5f),IM_COL32(255,220,100,255),localTime.c_str());
        }
        if(!delta.empty()){
            draw->AddText(font,timePx,ImVec2(deltaX+1,deltaY+1),IM_COL32(0,0,0,230),delta.c_str());
            draw->AddText(font,timePx,ImVec2(deltaX,deltaY),IM_COL32(255,255,255,255),delta.c_str());
        }
    };
    for(const auto& c:cities){add(c,true);if(accepted.size()>=120)break;}
    if(!settings.majorOnly){const auto& nearby=places.query(camera,extent.x,extent.y);for(const auto& c:nearby){add(c,false);if(accepted.size()>=120)break;}}
    draw->PopClipRect();
}
// Render the wallpaper's own typography into the SDR DIB, independently of
// the right-hand ImGui controller. Place selection uses the same map geometry.
class WallpaperOverlay {
    HFONT cityFont_[4]{},clockFont_=nullptr,prefixFont_=nullptr,dateFont_=nullptr;
    int lastHeight_=0;
    static HFONT font(int px,int weight,const wchar_t* face){
        return CreateFontW(-px,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,face);
    }
    void fonts(int height){
        if(lastHeight_==height&&cityFont_[0]&&cityFont_[1]&&cityFont_[2]&&cityFont_[3]&&clockFont_&&prefixFont_&&dateFont_)return;lastHeight_=height;
        for(auto f:cityFont_)if(f)DeleteObject(f);if(clockFont_)DeleteObject(clockFont_);if(prefixFont_)DeleteObject(prefixFont_);if(dateFont_)DeleteObject(dateFont_);
        const int cityPx=std::clamp(int(height*.0125),17,29);
        for(int i=0;i<4;++i)cityFont_[i]=font(std::max(9,int(std::lround(cityPx*cityFontScale[i]))),FW_NORMAL,L"Microsoft YaHei UI");
        clockFont_=font(std::clamp(int(height*.043),40,100),FW_LIGHT,L"Segoe UI Light");
        prefixFont_=font(std::clamp(int(height*.043),40,100),FW_LIGHT,L"Segoe UI Light");
        dateFont_=font(std::clamp(int(height*.019),22,45),FW_NORMAL,L"Microsoft YaHei UI");
    }
    static std::wstring wide(const std::string& s){
        int n=MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),nullptr,0);
        if(n<=0)return {};std::wstring w(size_t(n),L'\0');MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),w.data(),n);return w;
    }
    static void text(HDC dc,int x,int y,const std::wstring& s,COLORREF color,int shadow=1){
        SetTextColor(dc,RGB(8,12,20));TextOutW(dc,x+shadow,y+shadow,s.data(),int(s.size()));
        SetTextColor(dc,color);TextOutW(dc,x,y,s.data(),int(s.size()));
    }
    static int center(HDC dc,int width,const std::wstring& s){SIZE z{};GetTextExtentPoint32W(dc,s.data(),int(s.size()),&z);return (width-z.cx)/2;}
public:
    ~WallpaperOverlay(){for(auto f:cityFont_)if(f)DeleteObject(f);if(clockFont_)DeleteObject(clockFont_);if(prefixFont_)DeleteObject(prefixFont_);if(dateFont_)DeleteObject(dateFont_);}
    void draw(HDC dc,int w,int h,const std::vector<CityLabel>& cities,PlaceIndex& places,const nav::Camera& camera,const Settings& settings){
        const bool showCities=settings.showCities,showSurface=camera.surfaceView(),showClock=showSurface?settings.surfaceClock:settings.wallpaperClock;
        fonts(h);const int saved=SaveDC(dc);SetBkMode(dc,TRANSPARENT);
        const int topClock=std::max(12,int(h*.038)),clockHeight=std::clamp(int(h*.043),40,100);
        struct Box{int l,t,r,b;};std::vector<Box> accepted;accepted.reserve(128);
        if(showClock||showSurface)accepted.push_back({w/2-int(w*.18),topClock-8,w/2+int(w*.18),topClock+(showClock?clockHeight+std::max(48,int(h*.042)):0)+(showSurface?std::max(40,int(h*.040)):0)});
        int surfaceY=topClock;
        if(showCities&&cityFont_[0]){
            SelectObject(dc,cityFont_[0]);SetTextAlign(dc,TA_LEFT|TA_TOP);
            const auto eye=camera.position(),front=camera.forward(),right=camera.right(),up=camera.up();
            const bool ortho=camera.orthographic();const double radius=nav::radiusKm;
            const double focal=h/(2.0*(ortho?camera.orthoHalfHeight():std::tan(glm::radians(camera.fovY)*0.5)));
            const double altitude=camera.altitude();
            const int minPop=altitude>16000?2000000:altitude>6000?500000:altitude>1800?100000:altitude>500?25000:0;
            std::string clockPrefix;const int referenceOffset=settings.majorCityTime&&settings.majorCityOffset?wallpaperClockTime(settings,cities,clockPrefix).offset:0;
            auto dark=CreateSolidBrush(RGB(0,0,0)),white=CreateSolidBrush(RGB(255,255,255));
            SelectObject(dc,GetStockObject(NULL_PEN));
            auto add=[&](const CityLabel& c,bool baseCity){
                const bool major=baseCity&&majorCity(c);if(settings.majorOnly&&!major)return;
                if(accepted.size()>=120|| (baseCity&&c.population<minPop&&!c.capital&&!c.world))return;
                if(glm::dot(c.n,eye)<=(ortho?0.0:radius))return;
                const auto v=c.n*radius-eye;const double z=ortho?1.0:glm::dot(v,front);if(z<=0)return;
                const int x=int(std::lround(w*.5+focal*glm::dot(v,right)/z)),y=int(std::lround(h*.5-focal*glm::dot(v,up)/z));
                if(x<0||x>=w||y<0||y>=h)return;
                const auto label=wide(c.label(languageEnglish));if(label.empty())return;const int tier=cityFontTier(c,major);
                const auto localTime=wide(mapCityTimeSuffix(c,major&&settings.majorCityTime,settings.utc));
                const auto delta=wide(mapCityOffset(c,!localTime.empty()&&settings.majorCityOffset,settings.utc,referenceOffset));
                SelectObject(dc,cityFont_[tier]?cityFont_[tier]:cityFont_[0]);SIZE size{};GetTextExtentPoint32W(dc,label.data(),int(label.size()),&size);
                const int nameWidth=size.cx;
                const int timeTier=std::min(tier+1,3);
                const auto nameFont=cityFont_[tier]?cityFont_[tier]:cityFont_[0];
                const auto timeFont=cityFont_[timeTier]?cityFont_[timeTier]:nameFont;
                SIZE timeSize{},deltaSize{};
                if(!localTime.empty()){SelectObject(dc,timeFont);GetTextExtentPoint32W(dc,localTime.data(),int(localTime.size()),&timeSize);size.cx+=timeSize.cx;
                    if(!delta.empty())GetTextExtentPoint32W(dc,delta.data(),int(delta.size()),&deltaSize);SelectObject(dc,nameFont);}
                const int deltaX=x+8+(nameWidth-int(deltaSize.cx))/2,deltaY=y+int(size.cy)/2+2;
                Box box{delta.empty()?x-5:std::min(x-5,deltaX-3),y-size.cy/2-2,std::max(x+int(size.cx)+12,deltaX+int(deltaSize.cx)+5),delta.empty()?y+int(size.cy)/2+3:deltaY+int(deltaSize.cy)+3};
                if(box.l<0||box.t<0||box.r>=w||box.b>=h)return;
                for(auto b:accepted)if(box.l<b.r&&box.r>b.l&&box.t<b.b&&box.b>b.t)return;
                accepted.push_back(box);const int r=std::max(1,int(std::lround(3*cityFontScale[tier])));
                SelectObject(dc,dark);Ellipse(dc,x-r-1,y-r-1,x+r+2,y+r+2);
                SelectObject(dc,white);Ellipse(dc,x-r,y-r,x+r+1,y+r+1);
                text(dc,x+8,y-size.cy/2,label,RGB(255,255,255));
                if(!localTime.empty()){SelectObject(dc,timeFont);text(dc,x+8+nameWidth,y-timeSize.cy/2,localTime,RGB(255,220,100));}
                if(!delta.empty())text(dc,deltaX,deltaY,delta,RGB(255,255,255));
            };
            for(const auto& c:cities){add(c,true);if(accepted.size()>=120)break;}
            if(!settings.majorOnly)for(const auto& c:places.query(camera,w,h)){add(c,false);if(accepted.size()>=120)break;}
            SelectObject(dc,GetStockObject(HOLLOW_BRUSH));DeleteObject(dark);DeleteObject(white);
        }
        if(showClock&&clockFont_&&dateFont_){
            std::string prefix;ZoneTime zoned{};
            if(showSurface){
                const double lon=camera.longitude();
                const int solarSeconds=nav::localSolarSeconds(lon,settings.utc);
                const double meanEpoch=settings.utc+lon*240.0;
                const double meanTod=glm::mod(meanEpoch,86400.0);
                const auto solarEpoch=static_cast<std::time_t>(std::llround(meanEpoch+std::remainder(solarSeconds-meanTod,86400.0)));
                zoned=fixedTime(solarEpoch,0);prefix=tr("地表太阳时","Local solar time");
            }else zoned=wallpaperClockTime(settings,cities,prefix);
            auto local=zoned.tm;wchar_t stamp[32]{},date[64]{};
            std::wcsftime(stamp,32,L"%H:%M:%S",&local);
            std::wcsftime(date,64,languageEnglish?L"%Y-%m-%d  %A":L"%Y年%m月%d日",&local);
            std::wstring dates=date;
            if(!languageEnglish){const wchar_t* weekdays[]={L"星期日",L"星期一",L"星期二",L"星期三",L"星期四",L"星期五",L"星期六"};dates+=L"  ";dates+=weekdays[local.tm_wday];}
            SelectObject(dc,clockFont_);SetTextAlign(dc,TA_LEFT|TA_TOP);
            const std::wstring clock=stamp;
            const std::wstring heading=(showSurface||settings.clockPrefix)?wide(prefix):L"";
            SIZE timeSize{},prefixSize{};GetTextExtentPoint32W(dc,clock.data(),int(clock.size()),&timeSize);
            const int gap=heading.empty()?0:std::max(6,clockHeight/7);
            const auto headingFont=prefixFont_?prefixFont_:clockFont_;
            if(!heading.empty()){SelectObject(dc,headingFont);GetTextExtentPoint32W(dc,heading.data(),int(heading.size()),&prefixSize);}
            const int rowHeight=std::max(prefixSize.cy,timeSize.cy);
            const int x=(w-prefixSize.cx-gap-timeSize.cx)/2;
            if(!heading.empty())text(dc,x,topClock+(rowHeight-prefixSize.cy)/2,heading,RGB(255,255,255),2);
            SelectObject(dc,clockFont_);text(dc,x+prefixSize.cx+gap,topClock+(rowHeight-timeSize.cy)/2,clock,RGB(255,220,100),2);
            SelectObject(dc,dateFont_);const int dateY=topClock+std::max(clockHeight,rowHeight)+13;text(dc,center(dc,w,dates),dateY,dates,RGB(255,255,255),1);
            SIZE dateSize{};GetTextExtentPoint32W(dc,dates.data(),int(dates.size()),&dateSize);surfaceY=dateY+dateSize.cy+8;
        }
        if(showSurface&&dateFont_){
            const double lat=camera.latitude(),lon=camera.longitude();wchar_t coord[128]{};
            std::swprintf(coord,128,languageEnglish?L"Lat %.4f°%ls  /  Lon %.4f°%ls":L"纬度 %.4f°%ls  /  经度 %.4f°%ls",
                std::abs(lat),lat<0?L"S":L"N",std::abs(lon),lon<0?L"W":L"E");
            SelectObject(dc,dateFont_);SetTextAlign(dc,TA_LEFT|TA_TOP);
            text(dc,center(dc,w,coord),surfaceY,coord,RGB(255,255,255),1);
        }
        if(saved)RestoreDC(dc,saved);
    }
};
struct PathJob {
    int width=1280,height=800,spp=256,depth=5,directions=2,steps=32,sunSamples=2;
    int mode=0,completed=0; // 0 live, 1 rendering, 2 output
    bool hdr=true,prepared=false,paused=false;
    uint32_t tilesDone=0,tilesTotal=0;
    int view=0; // 0 path, 1 realtime reference, identical viewport
    Frame frame{};
    Settings settings{};
    Clock::time_point start{};
    double elapsed=0;
    fs::path file;
};
static void pathPanel(PathJob& p,Settings& s,bool& valid,std::string& status){
    section(tr("离线路径追踪","Offline path tracing"));
    ImGui::TextWrapped(tr("独立于实时 LUT 的球形大气多次散射、陆地漫反射、海面 GGX。渲染时锁定相机与时间。","Independent spherical-atmosphere path tracing, diffuse land and GGX ocean. Camera and time are frozen during rendering."));
    if(p.mode==0){
        int res[2]={p.width,p.height};
        ImGui::TextDisabled(tr("输出宽 / 高","Output width / height"));ImGui::SetNextItemWidth(-1);
        if(ImGui::InputInt2("##ptres",res)){p.width=std::clamp(res[0],64,7680);p.height=std::clamp(res[1],64,4320);}
        const float half=halfWidth();
        if(ImGui::Button("1280×800",ImVec2(half,0))){p.width=1280;p.height=800;}
        ImGui::SameLine();if(ImGui::Button("2560×1600",ImVec2(-1,0))){p.width=2560;p.height=1600;}
        ImGui::TextDisabled(tr("每像素路径数 (SPP)","Samples per pixel (SPP)"));ImGui::SetNextItemWidth(-1);
        ImGui::SliderInt("##ptspp",&p.spp,1,2048,"%d SPP",ImGuiSliderFlags_Logarithmic);
        ImGui::TextDisabled(tr("最大反弹深度","Maximum bounce depth"));ImGui::SetNextItemWidth(-1);ImGui::SliderInt("##ptdepth",&p.depth,1,12);
        ImGui::TextDisabled(tr("每段大气积分步数","Atmosphere steps per segment"));ImGui::SetNextItemWidth(-1);ImGui::SliderInt("##ptsteps",&p.steps,8,128);
        ImGui::TextDisabled(tr("每阶球面分裂数 (1–1024)","Sphere splits per bounce (1–1024)"));ImGui::SetNextItemWidth(-1);if(ImGui::InputInt("##ptdirs",&p.directions,1,16))p.directions=std::clamp(p.directions,1,1024);
        if(p.directions>16)ImGui::TextColored(ImVec4(1.0f,.67f,.26f,1),tr("高分裂数可能需要很长时间。请先用低分辨率和少量 SPP 测试。","High split counts can be very slow. Test with low resolution and few SPP first."));
        ImGui::Checkbox(tr("太阳圆盘积分","Solar disk integration"),&s.disk);
        if(s.disk){
            ImGui::TextDisabled(tr("每次光源查询的圆盘采样","Disk samples per light query"));ImGui::SetNextItemWidth(-1);ImGui::SliderInt("##ptsun",&p.sunSamples,1,32);
        }
        ImGui::Checkbox(tr("同时保存线性 HDR","Also save linear HDR"),&p.hdr);
        if(ImGui::Button(tr("开始渲染","Start render"),ImVec2(-1,38))){p.mode=1;p.completed=0;p.prepared=false;p.paused=false;p.tilesDone=p.tilesTotal=0;p.view=0;p.elapsed=0;p.start=Clock::now();p.file.clear();s.live=s.animate=false;status.clear();}
    }else{
        ImGui::Text("%d × %d  |  %d / %d SPP",p.width,p.height,p.completed,p.spp);
        double partial=p.tilesTotal>0?double(p.tilesDone)/double(p.tilesTotal):0;
        double work=double(p.completed)+partial;
        char progress[32];std::snprintf(progress,sizeof(progress),"%.3f%%",100.0*work/p.spp);
        ImGui::ProgressBar(float(work/p.spp),ImVec2(-1,0),progress);
        if(p.mode==1){
            ImGui::Text(tr("当前 SPP 图块 %u / %u","Current SPP tiles %u / %u"),p.tilesDone,p.tilesTotal);
            ImGui::ProgressBar(float(partial),ImVec2(-1,0));
        }
        ImGui::TextColored(ImVec4(.50f,.78f,1,1),"%s",p.view==0?tr("当前：路径追踪","Current: path tracing"):tr("当前：实时 LUT","Current: realtime LUT"));
        if(ImGui::Button(p.view==0?tr("切换到实时 LUT  [C]","Switch to realtime LUT [C]"):tr("切换到路径追踪  [C]","Switch to path tracing [C]"),ImVec2(-1,38)))p.view=1-p.view;
        ImGui::TextDisabled(tr("相同视角 / 时间 / 曝光 / 色调映射","Same view / time / exposure / tone map"));
        ImGui::Text(tr("已用 %.1f 秒","Elapsed %.1f s"),p.elapsed);
        if(work>0.0 && p.mode==1){
            double remain=p.elapsed*(p.spp-work)/work;
            if(remain>=3600)ImGui::Text(tr("预计剩余 %.2f 小时","Remaining %.2f h"),remain/3600.0);
            else if(remain>=60)ImGui::Text(tr("预计剩余 %.1f 分钟","Remaining %.1f min"),remain/60.0);
            else ImGui::Text(tr("预计剩余 %.1f 秒","Remaining %.1f s"),remain);
            if(p.completed==0)ImGui::TextDisabled(tr("首个 SPP 的估时将随图块更新","First-SPP estimate updates with tiles"));
        }
        if(p.mode==1){
            if(ImGui::Button(p.paused?tr("继续渲染","Resume render"):tr("暂停渲染","Pause render"),ImVec2(-1,34)))p.paused=!p.paused;
            if(p.paused)ImGui::TextDisabled(tr("已暂停，保留当前采样进度","Paused; samples preserved"));
            if(ImGui::Button(tr("取消并返回实时","Cancel and return to realtime"),ImVec2(-1,36))){p.mode=0;valid=false;status=tr("渲染已取消","Render canceled");}
        }else{
            ImGui::TextColored(ImVec4(.45f,.9f,.65f,1),tr("渲染完成","Render complete"));
            if(!p.file.empty())ImGui::TextWrapped("%s",p.file.u8string().c_str());
            if(ImGui::Button(tr("返回实时","Return to realtime"),ImVec2(-1,36))){p.mode=0;valid=false;}
        }
    }
}
static int interactive(const fs::path& base,const fs::path& uiSmoke={},int smokePage=0,bool comparePreview=false,bool progressPreview=false,InstanceGuard* instance=nullptr,bool initialWallpaper=false) {
    if(!glfwInit()) throw std::runtime_error("GLFW initialization failed");
    struct GlfwGuard{~GlfwGuard(){glfwTerminate();}} guard;
    glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);
    GLFWwindow* w=glfwCreateWindow(1440,900,"Grafun Earth | Realtime",nullptr,nullptr);
    if(!w) throw std::runtime_error("Window creation failed");
    struct WindowGuard{GLFWwindow* w;~WindowGuard(){glfwDestroyWindow(w);}} windowGuard{w};
    IMGUI_CHECKVERSION(); ImGui::CreateContext();
    struct ImGuiGuard{~ImGuiGuard(){ImGui::DestroyContext();}} imguiGuard;
    ImGui::StyleColorsDark();
    ImGuiStyle& sty=ImGui::GetStyle();
    sty.WindowRounding=0; sty.ChildRounding=6; sty.FrameRounding=4; sty.GrabRounding=4;
    sty.WindowPadding=ImVec2(12,12);sty.ItemSpacing=ImVec2(9,10);sty.FramePadding=ImVec2(8,6);
    sty.Colors[ImGuiCol_Button]=ImVec4(.09f,.14f,.22f,1);
    sty.Colors[ImGuiCol_ButtonHovered]=ImVec4(.16f,.25f,.38f,1);
    sty.Colors[ImGuiCol_ButtonActive]=ImVec4(.19f,.39f,.60f,1);
    sty.Colors[ImGuiCol_WindowBg]=ImVec4(.025f,.035f,.055f,1);
    sty.Colors[ImGuiCol_ChildBg]=ImVec4(.045f,.058f,.08f,1);
    ImGuiIO& io=ImGui::GetIO();io.IniFilename=nullptr;
    const char* font="C:/Windows/Fonts/msyh.ttc";
    if(fs::exists(font)) io.Fonts->AddFontFromFileTTF(font,16.0f,nullptr,io.Fonts->GetGlyphRangesChineseFull());
    else io.Fonts->AddFontDefault();
    Renderer r; r.init(base,w);r.initGui(w);
    Settings s; nav::Camera camera;camera.fovY=90.0;daylight(camera,s.utc);camera.setAltitude(3123.822);
    std::future<livecloud::Result> cloudJob;auto nextCloudCheck=Clock::time_point::min();
    const auto cloudCancel=std::make_shared<std::atomic_bool>(false);
    struct CancelCloudOnExit{std::shared_ptr<std::atomic_bool> flag;~CancelCloudOnExit(){flag->store(true);}} cancelCloudOnExit{cloudCancel};
    bool checkedLocalCloud=false,cloudJobCacheOnly=false;
    const auto cities=loadCities(base);
    PlaceIndex places(base/"assets"/"places.bin");
    if(!uiSmoke.empty())s.showCities=true;
    Frame previous{}; bool valid=false,showPanel=true,dragging=false,fullscreen=false;
    WallpaperHost wallpaper;WallpaperOverlay wallpaperOverlay;std::vector<uint32_t> wallpaperPixels;
    WINDOWPLACEMENT normalPlacement{sizeof(WINDOWPLACEMENT)};bool controllerDocked=false,firstWallpaperFrame=false;
    auto dockController=[&]{auto h=glfwGetWin32Window(w);normalPlacement.length=sizeof(normalPlacement);controllerDocked=GetWindowPlacement(h,&normalPlacement)!=FALSE;
        if(!controllerDocked)return;auto rect=wallpaper.screen();MONITORINFO mi{sizeof(MONITORINFO)};
        if(GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST),&mi))rect=mi.rcWork;
        const int width=std::clamp(int(405.0*GetDpiForWindow(h)/96.0),405,700);
        ShowWindow(h,SW_RESTORE);SetWindowPos(h,HWND_TOP,rect.right-width,rect.top,width,rect.bottom-rect.top,SWP_NOACTIVATE);};
    auto restoreController=[&]{if(controllerDocked){auto h=glfwGetWin32Window(w);SetWindowPlacement(h,&normalPlacement);ShowWindow(h,normalPlacement.showCmd==SW_SHOWMAXIMIZED?SW_SHOWMAXIMIZED:SW_SHOWNORMAL);controllerDocked=false;}};
    auto stopWallpaper=[&]{wallpaper.leave();camera.setSurfaceView(false);restoreController();r.setAsynchronousPresent(false);valid=false;showPanel=true;dragging=false;};
    auto toggleController=[&]{auto h=glfwGetWin32Window(w);if(IsIconic(h)){ShowWindow(h,SW_RESTORE);SetForegroundWindow(h);}else glfwIconifyWindow(w);};
    int windowX=0,windowY=0,windowW=1440,windowH=900;bool wasMaximized=false;
    glm::dvec2 prevMouse{};
    auto last=Clock::now(); double renderMs=0;
    std::string status;int smokeFrames=0,page=std::clamp(smokePage,0,6);
    PathJob pt;bool comparisonCaptured=false,progressCaptured=false;int previewBatches=0;
    if(comparePreview){page=6;pt.mode=1;pt.spp=128;pt.start=Clock::now();}
    if(progressPreview){page=6;pt.mode=1;pt.width=2560;pt.height=1600;pt.spp=253;pt.directions=16;s.disk=false;pt.start=Clock::now();}
    while(true) {
        if(glfwWindowShouldClose(w)){if(!wallpaper.active())break;glfwSetWindowShouldClose(w,GLFW_FALSE);glfwIconifyWindow(w);}
        if(wallpaper.active()&&(wallpaper.exitRequested()||!wallpaper.alive()))stopWallpaper();
        if(wallpaper.active()&&wallpaper.uiRequested())toggleController();
        // HTTP and WIC decoding run on a worker; the Vulkan swap is on the render thread.
        if(pt.mode==0){
            if(cloudJob.valid()&&cloudJob.wait_for(std::chrono::seconds(0))==std::future_status::ready){
                auto result=cloudJob.get();s.cloudFetching=false;s.cloudReceived=result.received;s.cloudStatus=result.status;
                if(!result.pixels.bytes.empty()&&s.liveClouds){try{r.replaceLiveCloud(result.pixels);s.cloudLiveActive=true;valid=false;}catch(const std::exception& e){s.cloudStatus=e.what();}}
                if(cloudJobCacheOnly){
                    const auto age=std::time(nullptr)-result.checked;
                    const auto remaining=(result.ok&&age>=0&&age<1800)?1800-age:0;
                    nextCloudCheck=Clock::now()+std::chrono::seconds(remaining);
                }else nextCloudCheck=Clock::now()+std::chrono::minutes(result.ok?30:10);
                cloudJobCacheOnly=false;
            }
            const bool wantLive=s.liveClouds&&s.clouds;
            if(s.cloudLiveActive!= (wantLive&&r.hasLiveCloud())){s.cloudLiveActive=r.selectLiveCloud(wantLive);valid=false;}
            if(wantLive&&!cloudJob.valid()){
                if(!checkedLocalCloud){
                    checkedLocalCloud=true;
                    if(fs::exists(base/"cloud-cache"/"clouds.jpg")){
                        s.cloudFetching=true;cloudJobCacheOnly=true;
                        cloudJob=std::async(std::launch::async,[base]{return livecloud::loadCached(base);});
                    }
                }
                if(!cloudJob.valid()&&(s.cloudRefresh||Clock::now()>=nextCloudCheck)){
                    s.cloudRefresh=false;s.cloudFetching=true;
                    const bool needPixels=!r.hasLiveCloud();
                    cloudJob=std::async(std::launch::async,[base,needPixels,cloudCancel]{return livecloud::fetch(base,needPixels,false,cloudCancel);});
                }
            }
        }
        if(instance&&instance->activationRequested()){auto h=glfwGetWin32Window(w);if(IsIconic(h))ShowWindow(h,SW_RESTORE);SetForegroundWindow(h);showPanel=true;}
        glfwPollEvents();
        int fw=0,fh=0;glfwGetFramebufferSize(w,&fw,&fh);
        auto tick=Clock::now();double dt=std::min(0.1,std::chrono::duration<double>(tick-last).count());last=tick;
        if(pt.mode==0){const double oldUtc=s.utc;if(s.live)s.utc=nowUTC(); else if(s.animate)s.utc+=dt*s.timeSpeed;if(s.inertialCamera)camera.rebaseInertial(oldUtc,s.utc); s.cloudRotation=std::remainder(s.cloudRotation+s.cloudSpeed*dt*(s.animate?s.timeSpeed:1.0)/3600.0,360.0);}
        if(wallpaper.active()){
            auto in=wallpaper.input();const glm::dvec2 viewport(wallpaper.width(),wallpaper.height());
            if(in.dragging)camera.drag({in.before.x,in.before.y},{in.after.x,in.after.y},viewport);
            if(in.wheel)camera.scroll(double(in.wheel)/WHEEL_DELTA,{in.pointer.x,in.pointer.y},viewport);
        }
        auto capWallpaper=[&]{if(wallpaper.active()&&s.wallpaperFps>0){const auto period=std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0/s.wallpaperFps));std::this_thread::sleep_until(tick+period);}};
        auto updateWallpaper=[&](uint32_t width,uint32_t height){
            r.readWallpaper(wallpaperPixels);
            if(!wallpaper.present(wallpaperPixels.data(),int(width),int(height),[&](HDC dc,int w,int h){wallpaperOverlay.draw(dc,w,h,cities,places,camera,s);})){status=tr("壁纸合成失败：","Wallpaper composition failed: ")+wallpaper.error();std::ofstream(base/"wallpaper_debug.log",std::ios::app)<<status<<"\n";stopWallpaper();}
            else if(firstWallpaperFrame){std::ofstream(base/"wallpaper_debug.log",std::ios::app)<<"First wallpaper frame submitted: "<<width<<"x"<<height<<"\n";firstWallpaperFrame=false;}
        };
        if(fw<=0||fh<=0||glfwGetWindowAttrib(w,GLFW_ICONIFIED)){
            if(wallpaper.active()){
                const uint32_t rw=std::max(16,int(std::lround(wallpaper.width()*s.scale))),rh=std::max(16,int(std::lround(wallpaper.height()*s.scale)));
                const bool changed=r.target(rw,rh);auto f=frameOf(camera,s);
                r.render(f,displayOf(s),changed||!valid||std::memcmp(&previous,&f,sizeof(f))!=0,{},s.camera,false,false);
                previous=f;valid=true;updateWallpaper(rw,rh);capWallpaper();
            }else glfwWaitEventsTimeout(.1);
            continue;
        }
        r.resizeWindow(fw,fh);
        ImGui_ImplVulkan_NewFrame();ImGui_ImplGlfw_NewFrame();ImGui::NewFrame();
        bool capture=false,saveHDR=false,changeFullscreen=false,startWallpaper=initialWallpaper,hideController=false,restartRequested=false,exitRequested=false;
        initialWallpaper=false;
        if(!io.WantTextInput){
            if(ImGui::IsKeyPressed(ImGuiKey_U,false)||ImGui::IsKeyPressed(ImGuiKey_H,false)){if(wallpaper.active())hideController=true;else showPanel=!showPanel;}
            if(!wallpaper.active()&&ImGui::IsKeyPressed(ImGuiKey_F11,false))changeFullscreen=true;
        }
        if(pt.mode!=0 && pt.prepared && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_C,false))pt.view=1-pt.view;
        if(!io.WantTextInput && pt.mode==0){
            if(ImGui::IsKeyPressed(ImGuiKey_Escape,false)) dragging=false;

            if(ImGui::IsKeyPressed(ImGuiKey_0,false)||ImGui::IsKeyPressed(ImGuiKey_Keypad0,false))camera.setFlightMode(0);
            if(ImGui::IsKeyPressed(ImGuiKey_1,false)){if(wallpaper.active())camera.setSurfaceView(true);else camera.setFlightMode(1);}
            if(!wallpaper.active()&&ImGui::IsKeyPressed(ImGuiKey_2,false))camera.setFlightMode(2);
            if(!wallpaper.active()&&ImGui::IsKeyPressed(ImGuiKey_3,false))camera.setFlightMode(3);
            if(ImGui::IsKeyPressed(ImGuiKey_End,false))camera.rectify();
            if(ImGui::IsKeyPressed(ImGuiKey_X,false))camera.stop();
            if(!wallpaper.active())camera.roll((double(ImGui::IsKeyDown(ImGuiKey_Q))-double(ImGui::IsKeyDown(ImGuiKey_E)))*dt*1.4);
        }
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,showPanel?ImVec2(8,8):ImVec2(0,0));
        ImGui::Begin("Grafun Earth",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus);
        if(showPanel){
            const float panelWidth=wallpaper.active()?std::max(1.0f,io.DisplaySize.x-16.0f):std::clamp(io.DisplaySize.x*0.26f,320.0f,380.0f);
            ImGui::BeginChild("controls",ImVec2(panelWidth,0),ImGuiChildFlags_Borders,
                ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
            if(ImGui::Button(tr("退出程序","Exit application"),ImVec2(-1,30))){
                if(pt.mode==1)ImGui::OpenPopup("##confirmExitRender");else exitRequested=true;
            }
            if(ImGui::BeginPopupModal("##confirmExitRender",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
                ImGui::TextUnformatted(tr("退出会丢失当前未完成的路径追踪进度。","Exit will discard the unfinished path tracing render."));
                if(ImGui::Button(tr("退出","Exit"))){exitRequested=true;ImGui::CloseCurrentPopup();}
                ImGui::SameLine();if(ImGui::Button(tr("取消","Cancel")))ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            ImGui::TextColored(ImVec4(.50f,.78f,1,1),"GRAFUN  /  EARTH");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100);
            if(ImGui::BeginCombo("##language",languageEnglish?"English":"中文")){
                if(ImGui::Selectable("中文",!languageEnglish)){languageEnglish=false;saveLanguage(base);status.clear();}
                if(ImGui::Selectable("English",languageEnglish)){languageEnglish=true;saveLanguage(base);status.clear();}
                ImGui::EndCombo();
            }
            ImGui::TextDisabled(pt.mode==0?tr("实时球面大气 · 地球漫游","Realtime atmosphere · Earth explorer"):tr("离线渲染 · 路径追踪","Offline rendering · Path tracing"));
            ImGui::Text("%.2f %s  /  %.2f %s",std::abs(camera.latitude()),camera.latitude()<0?"S":"N",std::abs(camera.longitude()),camera.longitude()<0?"W":"E");
            ImGui::TextDisabled("%s",utcLabel(s.utc).c_str());
            ImGui::Spacing();
            const char* pages[]={tr("导航","Navigate"),tr("时间","Time"),tr("环境","Environment"),tr("画质","Quality"),tr("相机","Camera"),tr("后期","Effects")};
            const int columns=languageEnglish?3:6;
            const float tabw=(ImGui::GetContentRegionAvail().x-(columns-1)*ImGui::GetStyle().ItemSpacing.x)/columns;
            for(int i=0;i<6;i++){
                ImGui::PushID(i);
                const bool selected=page==i;
                if(selected)ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.16f,.34f,.55f,1));
                if(ImGui::Button(pages[i],ImVec2(i%columns==columns-1?-1.0f:tabw,32)))page=i;
                if(selected)ImGui::PopStyleColor();
                ImGui::PopID();
                if(i%columns!=columns-1)ImGui::SameLine();
            }
            ImGui::BeginDisabled(wallpaper.active());if(ImGui::Button(pt.mode==0?tr("离线路径追踪","Offline path tracing"):tr("查看渲染进度","View render progress"),ImVec2(-1,30)))page=6;ImGui::EndDisabled();
            ImGui::Separator();
            const float bodyHeight=std::max(85.f,ImGui::GetContentRegionAvail().y-(wallpaper.active()?170.f:145.f));
            ImGui::BeginChild("settings_page",ImVec2(0,bodyHeight),ImGuiChildFlags_None);
            if(pt.mode!=0)page=6;
            switch(page){
                case 0: cameraPanel(camera,s,fullscreen,changeFullscreen,startWallpaper,wallpaper.active(),hideController,cities);break;
                case 1: timePanel(s,camera);break;
                case 2: environmentPanel(s);break;
                case 3: qualityPanel(s);break;
                case 4: photoPanel(camera,s);break;
                case 5: postPanel(s);break;
                case 6: pathPanel(pt,s,valid,status);break;
            }
            ImGui::EndChild();
            ImGui::SeparatorText(tr("导出","Export"));
            const float pair=halfWidth();
            ImGui::BeginDisabled(pt.mode==1);
            capture=ImGui::Button(tr("保存 PNG","Save PNG"),ImVec2(pair,0));ImGui::SameLine();
            saveHDR=ImGui::Button(tr("保存 HDR","Save HDR"),ImVec2(-1,0));ImGui::EndDisabled();
            ImGui::TextDisabled("%.2f ms / %.0f FPS",renderMs,io.Framerate);
            ImGui::BeginDisabled(pt.mode==1);
            if(ImGui::Button(tr("重启程序","Restart application"),ImVec2(-1,0)))restartRequested=true;
            ImGui::EndDisabled();
            if(!status.empty())ImGui::TextWrapped("%s",status.c_str());
            if(wallpaper.active()&&ImGui::Button(tr("最小化设置（壁纸继续）","Minimize settings (keep wallpaper)"),ImVec2(-1,0)))hideController=true;
            ImGui::EndChild();if(!wallpaper.active())ImGui::SameLine();
        }
        if(restartRequested||exitRequested){
            const bool wasWallpaper=wallpaper.active();
            ImGui::End();ImGui::PopStyleVar();ImGui::EndFrame();
            if(wasWallpaper)wallpaper.leave();
            return exitRequested?0:(wasWallpaper?restartWallpaper:restartNormal);
        }
        if(wallpaper.active()){
            const uint32_t rw=std::max(16,int(std::lround(wallpaper.width()*s.scale))),rh=std::max(16,int(std::lround(wallpaper.height()*s.scale)));
            const bool changed=r.target(rw,rh);auto f=frameOf(camera,s);
            const bool refresh=changed||!valid||std::memcmp(&previous,&f,sizeof(f))!=0;
            ImGui::End();ImGui::PopStyleVar();ImGui::Render();
            auto start=Clock::now();r.render(f,displayOf(s),refresh,{},s.camera);
            renderMs=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            previous=f;valid=true;updateWallpaper(rw,rh);
            if(capture||saveHDR){auto path=base/"renders"/("Earth_"+stamp()+(saveHDR?".hdr":".png"));try{r.save(path,saveHDR);status="Saved: "+path.filename().u8string();}catch(const std::exception& e){status=e.what();}}
            if(startWallpaper)stopWallpaper();else if(hideController&&wallpaper.active())glfwIconifyWindow(w);
            capWallpaper();continue;
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
        ImGui::BeginChild("viewport",ImVec2(0,0),ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        ImVec2 available=ImGui::GetContentRegionAvail();
        available.x=std::max(1.0f,available.x);available.y=std::max(1.0f,available.y);
        uint32_t rw=std::max(16,int(std::lround(available.x*io.DisplayFramebufferScale.x*s.scale)));
        uint32_t rh=std::max(16,int(std::lround(available.y*io.DisplayFramebufferScale.y*s.scale)));
        if(pt.mode!=0){rw=uint32_t(pt.width);rh=uint32_t(pt.height);}
        if(wallpaper.active()){rw=std::max(16,int(std::lround(wallpaper.width()*s.scale)));rh=std::max(16,int(std::lround(wallpaper.height()*s.scale)));}
        bool changed=r.target(rw,rh);
        if(pt.mode==1 && !pt.prepared){pt.frame=frameOf(camera,s);pt.settings=s;camera.stop();}
        ImVec2 top=ImGui::GetCursorScreenPos();
        ImVec2 imageSize=available;
        if(pt.mode!=0){float aspect=float(rw)/float(rh);imageSize.x=std::min(available.x,available.y*aspect);imageSize.y=imageSize.x/aspect;
            ImGui::SetCursorScreenPos(ImVec2(top.x+(available.x-imageSize.x)*0.5f,top.y+(available.y-imageSize.y)*0.5f));}
        uint64_t id=(pt.mode!=0 && pt.prepared && pt.view==1 && r.referenceTextureId())?r.referenceTextureId():r.textureId();
        ImGui::Image((ImTextureID)id,imageSize);
        bool hovered=ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        const glm::dvec2 viewport(available.x,available.y);
        const glm::dvec2 pos(io.MousePos.x-top.x,io.MousePos.y-top.y);
        if(pt.mode==0 && hovered && (ImGui::IsMouseClicked(0)||ImGui::IsMouseClicked(1))) {dragging=true;prevMouse=pos;}
        if(pt.mode!=0)dragging=false;
        if(!ImGui::IsMouseDown(0)&&!ImGui::IsMouseDown(1))dragging=false;
        if(dragging){camera.drag(prevMouse,pos,viewport);prevMouse=pos;}
        if(pt.mode==0 && hovered&&io.MouseWheel!=0)camera.scroll(io.MouseWheel,pos,viewport);
        if(pt.mode==0 && !io.WantTextInput&&(hovered||dragging||!showPanel)){
            auto axis=[](ImGuiKey p,ImGuiKey n){return double(ImGui::IsKeyDown(p))-double(ImGui::IsKeyDown(n));};

            camera.move(dt,axis(ImGuiKey_D,ImGuiKey_A),axis(ImGuiKey_W,ImGuiKey_S),axis(ImGuiKey_R,ImGuiKey_F),io.KeyShift?4.0:1.0);
        }else if(pt.mode==0 && camera.freeFlight)camera.move(dt,0,0,0);
        if(!wallpaper.active()&&pt.mode==0 && s.showCities)drawCities(cities,places,camera,top,available,s);
        ImGui::EndChild();ImGui::PopStyleVar();ImGui::End();ImGui::PopStyleVar();
        auto f=frameOf(camera,s);
        const bool refresh=changed||!valid||std::memcmp(&previous,&f,sizeof(f))!=0;
        ImGui::Render();
        auto start=Clock::now();
        const bool smokeShot=!uiSmoke.empty() && ++smokeFrames==3;
        CameraOptions cameraOptions=s.camera;
        cameraOptions.adaptation=1.0f-std::pow(1.0f-s.camera.adaptation,float(dt*60.0));
        if(pt.mode!=0){
            CameraOptions post=pt.settings.camera;post.lens=false;post.adaptation=1.0f;
            if(pt.mode==1 && !pt.prepared){
                // Capture a reference at exactly the requested output extent,
                // time, view and camera exposure, without presenting twice.
                r.render(pt.frame,displayOf(pt.settings),true,{},post,false,false);
                r.captureReference();pt.prepared=true;pt.tilesTotal=r.traceTileCount(pt.directions);
                if(pt.settings.camera.automatic){
                    pt.settings.manualEV=r.meteredEV(pt.settings.exposure);
                    pt.settings.camera.automatic=false;
                }
                post=pt.settings.camera;post.lens=false;post.adaptation=1.0f;
            }
            if(pt.mode==1 && !pt.paused){
                pt.tilesDone=r.traceBatch(pt.frame,uint32_t(pt.completed),pt.depth,pt.directions,pt.steps,pt.settings.disk?pt.sunSamples:0,pt.tilesDone,16.0);
                if(pt.tilesDone>=pt.tilesTotal){pt.completed++;pt.tilesDone=0;}
                r.render(pt.frame,displayOf(pt.settings),true,{},post,true);
                pt.elapsed+=std::chrono::duration<double>(Clock::now()-start).count();
                if(progressPreview && !progressCaptured && ++previewBatches>=32)pt.paused=true;
                if(pt.completed>=pt.spp){
                    pt.file=base/"renders"/("Earth_PT_"+stamp()+".png");
                    try{
                        r.save(pt.file,false);
                        r.saveReference(pt.file.parent_path()/(pt.file.stem().wstring()+L"_LUT.png"));
                        if(pt.hdr){auto hdr=pt.file;hdr.replace_extension(".hdr");r.save(hdr,true);}
                        status=tr("已自动保存路径 PNG、实时 LUT PNG","Saved path PNG, realtime LUT PNG")+std::string(pt.hdr?" + HDR":"");
                        pt.mode=2;
                    }catch(const std::exception& e){status=e.what();pt.mode=2;pt.file.clear();}
                }
            }else{
                fs::path shot;
                if(progressPreview && pt.paused && !progressCaptured){
                    shot=base/"renders"/"ProgressUI.png";fs::create_directories(shot.parent_path());progressCaptured=true;
                }
                if(comparePreview && !comparisonCaptured && !pt.file.empty()){
                    shot=pt.file.parent_path()/(pt.file.stem().wstring()+L"_CompareUI.png");
                    comparisonCaptured=true;
                }
                r.render(pt.frame,displayOf(pt.settings),false,shot,post,true);
            }
        }else r.render(f,displayOf(s),refresh,smokeShot?uiSmoke:fs::path{},cameraOptions);
        renderMs=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        if(wallpaper.active())updateWallpaper(rw,rh);
        if(startWallpaper&&pt.mode==0&&!fullscreen){
            if(wallpaper.active()){wallpaper.leave();r.setAsynchronousPresent(false);}
            else if(wallpaper.enter(glfwGetWin32Window(w))){dragging=false;camera.setFlightMode(0);camera.stop();showPanel=true;r.setAsynchronousPresent(true);dockController();firstWallpaperFrame=true;std::ofstream(base/"wallpaper_debug.log")<<"Entered wallpaper layer "<<wallpaper.width()<<"x"<<wallpaper.height()<<"\n";}
            else {status=tr("无法进入壁纸模式：","Wallpaper unavailable: ")+wallpaper.error();std::ofstream(base/"wallpaper_debug.log")<<status<<"\n";}
        }
        if(changeFullscreen&&!wallpaper.active()){
            if(!fullscreen){
                glfwGetWindowPos(w,&windowX,&windowY);glfwGetWindowSize(w,&windowW,&windowH);
                wasMaximized=glfwGetWindowAttrib(w,GLFW_MAXIMIZED)==GLFW_TRUE;
                GLFWmonitor* target=glfwGetPrimaryMonitor();int count=0;GLFWmonitor** mons=glfwGetMonitors(&count);
                int cx=windowX+windowW/2,cy=windowY+windowH/2;
                for(int i=0;i<count;i++){int mx,my;glfwGetMonitorPos(mons[i],&mx,&my);const GLFWvidmode* m=glfwGetVideoMode(mons[i]);
                    if(m&&cx>=mx&&cx<mx+m->width&&cy>=my&&cy<my+m->height){target=mons[i];break;}}
                if(target){const GLFWvidmode* m=glfwGetVideoMode(target);if(m){glfwSetWindowMonitor(w,target,0,0,m->width,m->height,m->refreshRate);fullscreen=true;}}
            }else{glfwSetWindowMonitor(w,nullptr,windowX,windowY,std::max(windowW,640),std::max(windowH,480),GLFW_DONT_CARE);if(wasMaximized)glfwMaximizeWindow(w);fullscreen=false;}
            valid=false;
        }
        previous=f;valid=pt.mode==0;
        if(smokeShot){r.save(uiSmoke.parent_path()/"ui_scene.png",false);glfwSetWindowShouldClose(w,GLFW_TRUE);}
        if(capture||saveHDR){
            auto path=base/"renders"/("Earth_"+stamp()+(saveHDR?".hdr":".png"));
            try {r.save(path,saveHDR);status="Saved: "+path.filename().u8string();}
            catch(const std::exception& e){status=e.what();}
        }
        capWallpaper();
    }
    return 0;
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    fs::path base;
    bool cli=false;
    const HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    struct ComGuard{HRESULT hr;~ComGuard(){if(SUCCEEDED(hr))CoUninitialize();}} comGuard{com};
    try {
        if(FAILED(com))throw std::runtime_error("COM initialization failed");
        base=exeFolder();loadLanguage(base);
        int argc=0; LPWSTR* argv=CommandLineToArgvW(GetCommandLineW(),&argc);
        if(!argv)throw std::runtime_error("Command line error");
        std::vector<std::wstring> args(argv,argv+argc);LocalFree(argv);
        cli=args.size()>1;
        if(args.size()==2&&args[1]==L"--live-cloud-probe"){
            auto result=std::async(std::launch::async,[base]{return livecloud::fetch(base,true);}).get();
            std::ofstream log(base/"live_cloud_probe.log");
            log<<result.status<<"\nDownloaded or cached pixels: "<<result.pixels.width<<"x"<<result.pixels.height<<"\n";
            if(result.pixels.bytes.empty())return 1;
            Renderer r;r.init(base,nullptr);r.replaceLiveCloud(result.pixels);r.target(320,200);
            Settings demo;demo.cloudLiveActive=true;nav::Camera cam;cam.fovY=90;daylight(cam,demo.utc);cam.setAltitude(3123.822);
            r.render(frameOf(cam,demo),displayOf(demo),true,{},demo.camera);
            r.save(base/"live_cloud_probe.png",false);
            log<<"GPU uploaded R8 cloud map and rendered: "<<r.hasLiveCloud()<<"\n";
            auto local=std::async(std::launch::async,[base]{return livecloud::loadCached(base);}).get();
            log<<"Local startup cache: "<<local.ok<<" / "<<local.pixels.width<<"x"<<local.pixels.height<<"\n";
            auto conditional=std::async(std::launch::async,[base]{return livecloud::fetch(base,false);}).get();
            log<<"Conditional update: "<<conditional.status<<"\n";
            if(!local.ok||!conditional.ok)return 1;
            return r.hasLiveCloud()?0:1;
        }
        if(args.size()==2 && args[1]==L"--instance-probe"){
            const std::wstring suffix=std::to_wstring(GetCurrentProcessId());
            const auto mutex=L"Local\\GrafunEarth.TestMutex."+suffix,event=L"Local\\GrafunEarth.TestEvent."+suffix;
            InstanceGuard first(mutex.c_str(),event.c_str());
            if(!first.owned())return 1;
            // Windows mutexes are recursive per thread, so simulate a separate launch on another thread.
            bool blocked=false;std::thread other([&]{InstanceGuard duplicate(mutex.c_str(),event.c_str());blocked=!duplicate.owned();});other.join();
            const bool signaled=first.activationRequested();
            first.release();InstanceGuard next(mutex.c_str(),event.c_str());
            std::ofstream log(base/"instance_probe.log");log<<"Duplicate blocked: "<<blocked<<"\nActivation signaled: "<<signaled<<"\nRestart lock reacquired: "<<next.owned()<<"\n";
            return blocked&&signaled&&next.owned()?0:1;
        }
        if(args.size()==2 && args[1]==L"--wallpaper-probe"){
            std::ofstream log(base/"wallpaper_probe.log");
            if(!glfwInit()){log<<"GLFW init failed";return 1;}
            glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
            GLFWwindow* temp=glfwCreateWindow(64,64,"Grafun hidden wallpaper test",nullptr,nullptr);
            if(!temp){log<<"Controller creation failed";glfwTerminate();return 1;}
            WallpaperHost probe;
            bool ok=probe.enter(glfwGetWin32Window(temp),true);
            log<<"Enter: "<<ok<<" "<<probe.error()<<"; monitor "<<probe.width()<<"x"<<probe.height()<<"\n";
            if(ok){
                nav::Camera camera;camera.reset(110,24,3123.822);camera.fovY=90;WallpaperOverlay overlay;
                const auto cities=loadCities(base);PlaceIndex places(base/"assets"/"places.bin");
                std::vector<uint32_t> pixels(size_t(probe.width())*probe.height(),0xff203040u);
                ok=probe.present(pixels.data(),probe.width(),probe.height(),[&](HDC dc,int w,int h){Settings demo;demo.majorCityTime=true;demo.majorCityOffset=true;demo.majorOnly=true;demo.clockMode=2;for(int n=0;n<int(cities.size());++n)if(cities[n].englishName=="Beijing"){demo.clockCity=n;break;}overlay.draw(dc,w,h,cities,places,camera,demo);});
                const auto changed=probe.countDifferentPixels(0xff203040u);
                log<<"Present: "<<ok<<" "<<probe.error()<<"\nOverlay pixels drawn: "<<changed<<"\n";
                int majors=0,mapped=0;for(const auto& c:cities)if(majorCity(c)){++majors;if(!c.timeZone.empty())++mapped;}
                log<<"Major cities with a timezone: "<<mapped<<"/"<<majors<<"\n";
                const auto b=cityClockTime(1798761600,"China Standard Time"),ny=cityClockTime(1798761600,"Eastern Standard Time"),summer=cityClockTime(1814400000,"Eastern Standard Time"),india=cityClockTime(1798761600,"India Standard Time");
                log<<"Offsets, Beijing "<<b.offset<<", New York winter "<<ny.offset<<", New York summer "<<summer.offset<<", India "<<india.offset<<"\n";
                Settings clockTest;clockTest.clockMode=1;clockTest.clockOffsetMinutes=480;clockTest.utc=1798761600;
                std::string prefix;const auto before=wallpaperClockTime(clockTest,cities,prefix);clockTest.utc+=3600;
                const auto after=wallpaperClockTime(clockTest,cities,prefix);
                auto beforeTm=before.tm,afterTm=after.tm;
                const bool clockFollows=before.valid&&after.valid&&_mkgmtime64(&afterTm)-_mkgmtime64(&beforeTm)==3600&&prefix=="UTC+8";
                const bool offsetsCorrect=relativeHours(ny.offset-b.offset)=="(-13h)"&&relativeHours(india.offset-b.offset)=="(-2.5h)"&&relativeHours(45)=="(+0.75h)"&&relativeHours(0)=="(0h)";
                log<<"Relative city timezone differences: "<<offsetsCorrect<<"\n";
                log<<"Wallpaper clock follows simulated UTC: "<<clockFollows<<"\n";
                ok=ok&&changed>500&&mapped==majors&&b.valid&&b.offset==480&&ny.valid&&ny.offset==-300&&summer.valid&&summer.offset==-240&&india.valid&&india.offset==330&&clockFollows&&offsetsCorrect;
                camera.setSurfaceView(true);camera.setSurfaceLocation(110,24);
                const bool surfaceOk=probe.present(pixels.data(),probe.width(),probe.height(),[&](HDC dc,int w,int h){Settings demo;demo.showCities=false;demo.surfaceClock=true;demo.utc=1798761600;overlay.draw(dc,w,h,cities,places,camera,demo);});
                const auto surfacePixels=probe.countDifferentPixels(0xff203040u);
                log<<"Surface solar clock and coordinates: "<<surfaceOk<<" / overlay pixels "<<surfacePixels<<"\n";
                ok=ok&&surfaceOk&&surfacePixels>500;
            }
            probe.leave();glfwDestroyWindow(temp);glfwTerminate();return ok?0:1;
        }
        if((args.size()==3||args.size()==4)&&args[1]==L"--ui-smoke")return interactive(base,args[2],args.size()==4?std::stoi(args[3]):0);
        if(args.size()==2 && args[1]==L"--compare-preview")return interactive(base,{},6,true);
        if(args.size()==2 && args[1]==L"--progress-preview")return interactive(base,{},6,false,true);
        if(!cli||(args.size()==2&&args[1]==L"--restart-wallpaper")){
            InstanceGuard instance;
            if(!instance.owned())return 0;
            const int result=interactive(base,{},0,false,false,&instance,cli);
            if(result!=restartNormal&&result!=restartWallpaper)return result;
            // All Vulkan/GLFW/wallpaper objects have been destroyed before releasing the lock.
            instance.release();
            if(!launchRestart(base,result==restartWallpaper))throw std::runtime_error("Unable to restart Grafun Earth");
            return 0;
        }
        return headless(base,args);
    } catch(const std::exception& e) {
        if(!base.empty()){std::ofstream log(base/"GrafunEarth_error.log");log<<e.what()<<"\n";}
        if(!cli)MessageBoxA(nullptr,e.what(),"Grafun Earth error",MB_ICONERROR);
        return 1;
    }
}
