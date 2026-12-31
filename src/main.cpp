#include "renderer.hpp"
#include "navigation.hpp"
#include "places.hpp"
#include <windows.h>
#include <GLFW/glfw3.h>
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
struct Settings {
    double utc = nowUTC();
    bool live = false, animate = false, disk = true, channelKnee = true;
    float timeSpeed = 600.0f, exposure = 0.50f, knee = 0.75f, manualEV=1.4f;
    CameraOptions camera;
    float bloomIntensity=0.04f;
    float cityLight=1.0f;
    bool showCities=true;
    bool cityScatter=true,clouds=true,aurora=true;
    float cloudSpeed=1.0f,auroraGain=1.0f;
    double cloudRotation=0.0;
    float galaxy = 1.0f, glow=1.0f, alpha=0.035f, scale=1.0f;
    int steps=32,cityDirections=31,sunSamples=12;
};
static Frame frameOf(const nav::Camera& camera,const Settings& s) {
    Frame f{};
    f.eye=glm::vec4(glm::vec3(camera.position()),float(camera.orthographic()?-camera.orthoHalfHeight():std::tan(glm::radians(camera.fovY)*0.5)));
    f.forward=glm::vec4(glm::vec3(camera.forward()),s.cityLight);
    f.right=glm::vec4(glm::vec3(camera.right()),s.galaxy);
    f.up=glm::vec4(glm::vec3(camera.up()),s.glow);
    f.sun=glm::vec4(glm::vec3(nav::sunDirection(s.utc)),s.alpha);
    f.quality=glm::ivec4((s.cityScatter?1:0)|(s.clouds?0:2),(s.cityScatter?s.cityDirections:0),s.steps,s.disk?s.sunSamples:0);
    auto lunar=glm::vec4(glm::vec3(glm::normalize(nav::moonPosition(s.utc)-camera.position())),float(nav::moonIrradiance(s.utc)));
    std::memcpy(&f.pass,&lunar,sizeof(lunar));
    auto q=glm::normalize(glm::quat_cast(nav::skyBasis(s.utc)));
    f.skyRotation=glm::vec4(float(q.x),float(q.y),float(q.z),float(q.w));
    f.environment=glm::vec4(s.clouds?float(glm::radians(std::remainder(s.cloudRotation,360.0))):0.0f,s.aurora?s.auroraGain:0.0f,float(std::remainder(s.utc*0.0004,6.283185307179586)),0.0f);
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
static void timePanel(Settings& s) {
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
}
static void cameraPanel(nav::Camera& c,Settings& s,bool fullscreen,bool& changeFullscreen) {
    section(tr("移动模式","Navigation mode"));
    const char* movement[]={tr("地图模式 (0)","Map mode (0)"),tr("自由飞行 (1)","Free flight (1)"),tr("飞船惯性 (2)","Spacecraft inertia (2)"),tr("飞机惯性 (3)","Aircraft inertia (3)")};
    int flightMode=c.flightMode();
    ImGui::SetNextItemWidth(-1);
    if(ImGui::Combo("##navigationMode",&flightMode,movement,4))c.setFlightMode(flightMode);
    if(c.freeFlight){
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
    if(ImGui::Button(fullscreen?tr("退出全屏 [F11]","Exit fullscreen [F11]"):tr("全屏模式 [F11]","Fullscreen [F11]"),ImVec2(-1,0)))changeFullscreen=true;

    section(tr("位置","Location"));
    ImGui::TextDisabled(tr("目标经度 / 纬度","Target longitude / latitude"));
    static float coord[2]={110.0f,24.0f};
    ImGui::SetNextItemWidth(-1);
    ImGui::InputFloat2("##location",coord,"%.4f");
    if(ImGui::Button(tr("前往经纬度","Go to coordinates"),ImVec2(-1,0)))c.reset(glm::clamp(double(coord[0]),-180.0,180.0),glm::clamp(double(coord[1]),-90.0,90.0),c.altitude());
    float h=float(c.altitude());
    ImGui::TextDisabled(tr("海拔高度","Altitude"));
    ImGui::SetNextItemWidth(-1);
    if(ImGui::SliderFloat("##altitude",&h,float(nav::minHeightKm),float(nav::maxHeightKm),"%.3f km",ImGuiSliderFlags_Logarithmic))c.setAltitude(h);
    ImGui::Checkbox(tr("显示地名（城市 / 城镇 / 村庄）","Place names (all levels)"),&s.showCities);
    if(s.showCities)ImGui::TextDisabled(tr("地名数据：GeoNames · CC BY 4.0","Place names: GeoNames · CC BY 4.0"));

    section(tr("快速定位","Quick navigation"));
    const float pair=halfWidth();
    if(ImGui::Button(tr("日照面","Day side"),ImVec2(pair,0)))daylight(c,s.utc);
    ImGui::SameLine();
    if(ImGui::Button(tr("夜晚面","Night side"),ImVec2(-1,0))){
        auto anti=-nav::sunDirection(s.utc);
        c.reset(glm::degrees(std::atan2(anti.x,anti.z)),glm::degrees(std::asin(anti.y)),14000);
    }
    if(ImGui::Button(tr("亚洲","Asia"),ImVec2(pair,0)))c.reset(110,24,14000);
    ImGui::SameLine();
    if(ImGui::Button(tr("地表平视","Surface horizon"),ImVec2(-1,0))){c.setAltitude(0.1);c.level();}
    if(ImGui::Button(tr("看向太阳","Look at Sun"),ImVec2(pair,0)))c.look(nav::sunDirection(s.utc));
    ImGui::SameLine();
    if(ImGui::Button(tr("看向月球","Look at Moon"),ImVec2(-1,0)))c.look(nav::moonPosition(s.utc)-c.position());

    if(ImGui::CollapsingHeader(tr("快捷键帮助","Keyboard shortcuts"))){
        ImGui::TextWrapped(tr("拖动：旋转地球 / 自由视角。滚轮：缩放 / 速度。WASD、R/F：移动。Q/E：滚转。Shift：加速。0–3：切换模式。End：归正。X：停止。U / H：隐藏或显示界面。F11：切换全屏。","Drag: rotate globe / free view. Wheel: zoom / speed. WASD, R/F: move. Q/E: roll. Shift: boost. 0–3: modes. End: level. X: stop. U/H: toggle UI. F11: fullscreen."));
    }
}
static void environmentPanel(Settings& s){
    section(tr("云层","Clouds"));ImGui::Checkbox(tr("显示全球云层","Show global clouds"),&s.clouds);
    ImGui::TextDisabled(tr("云层绕极轴流速（度/小时）","Cloud rotation speed (deg/hour)"));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##cloudspeed",&s.cloudSpeed,-360.0f,360.0f,"%.2f deg/h");
    ImGui::TextWrapped(tr("正值向东，负值向西；0 为静止。时间加速时云层同步加速。","Positive east, negative west; zero stops. Time acceleration also accelerates clouds."));
    if(ImGui::Button(tr("重置云层位置","Reset cloud rotation"),ImVec2(-1,0)))s.cloudRotation=0.0;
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
        ImGui::TextDisabled(tr("每步地球 Alpha 采样","Earth alpha samples per step"));
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderInt("##cityDirections",&s.cityDirections,4,128,tr("%d 点","%d samples"));
    }
    ImGui::TextWrapped(tr("使用真实夜景 Alpha，模拟城市灯光在大气中的散射。","Use satellite night-light alpha for atmospheric city-light scattering."));
    section(tr("海洋","Ocean"));
    ImGui::TextDisabled(tr("GGX 海面粗糙度","GGX ocean roughness"));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##alpha",&s.alpha,0.003f,0.15f,"%.3f",ImGuiSliderFlags_Logarithmic);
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
    int width=960,height=600,frames=1;bool moving=false,rotateView=false;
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
    auto start=Clock::now();
    for(int i=0;i<frames;i++){if(moving){s.utc+=60.0;s.cloudRotation=std::remainder(s.cloudRotation+s.cloudSpeed/60.0,360.0);}if(rotateView){auto d=glm::angleAxis(glm::radians(13.0),camera.up())*camera.forward();camera.look(d);}if(moving||rotateView)f=frameOf(camera,s);r.render(f,displayOf(s),true,{},s.camera);}
    double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count()/frames;
    r.save(out,out.extension()==L".hdr");
    std::ofstream log(out.wstring()+L".txt");
    log << r.name<<"\n"<<width<<"x"<<height<<", "<<s.camera.skyWidth<<"x"<<s.camera.skyRows<<" per LUT band, "<<s.steps<<" steps, "<<s.cityDirections<<" city directions, "<<(s.disk?s.sunSamples:0)<<" sun disk samples, "<<frames<<" frames, "<<ms<<" ms avg, LUT "<<(moving?"refreshed":"cached")<<"\n"
        <<utcLabel(s.utc)<<"\n";
    return 0;
}
static std::vector<CityLabel> loadCities(const fs::path& base) {
    std::vector<CityLabel> result;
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
        lon=glm::radians(lon);lat=glm::radians(lat);
        c.n={std::sin(lon)*std::cos(lat),std::sin(lat),std::cos(lon)*std::cos(lat)};
        result.push_back(std::move(c));
    }
    return result;
}
static void drawCities(const std::vector<CityLabel>& cities,PlaceIndex& places,const nav::Camera& camera,ImVec2 top,ImVec2 extent){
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
    auto add=[&](const CityLabel& c,bool baseCity){
        if(accepted.size()>=120)return;
        if(baseCity && c.population<minPop && !c.capital && !c.world)return;
        // Exact tangent-plane test: back-side cities cannot show through Earth.
        if(glm::dot(c.n,eye)<=(ortho?0.0:radius))return;
        const auto v=c.n*radius-eye;
        double z=ortho?1.0:glm::dot(v,front);if(z<=0.0)return;
        float x=float(top.x+extent.x*0.5+focal*glm::dot(v,right)/z);
        float y=float(top.y+extent.y*0.5-focal*glm::dot(v,up)/z);
        if(x<top.x||x>top.x+extent.x||y<top.y||y>top.y+extent.y)return;
        const auto& label=c.label(languageEnglish);
        ImVec2 sz=ImGui::CalcTextSize(label.c_str());
        Box box{x-5,y-8,x+sz.x+12,y+sz.y+3};
        if(box.l<top.x||box.r>top.x+extent.x||box.t<top.y||box.b>top.y+extent.y)return;
        bool collision=false;
        for(auto b:accepted)if(box.l<b.r&&box.r>b.l&&box.t<b.b&&box.b>b.t){collision=true;break;}
        if(collision)return;
        accepted.push_back(box);
        ImU32 point=c.capital?IM_COL32(255,217,140,245):c.level==2?IM_COL32(185,210,196,235):c.level==1?IM_COL32(198,231,255,240):IM_COL32(225,239,255,240);
        float rad=c.level==2?1.7f:2.2f;
        draw->AddCircleFilled(ImVec2(x,y),rad+1.4f,IM_COL32(0,0,0,220));
        draw->AddCircleFilled(ImVec2(x,y),rad,point);
        draw->AddText(ImVec2(x+8,y-7),IM_COL32(0,0,0,230),label.c_str());
        draw->AddText(ImVec2(x+7,y-8),IM_COL32(240,245,255,245),label.c_str());
    };
    for(const auto& c:cities){add(c,true);if(accepted.size()>=120)break;}
    const auto& nearby=places.query(camera,extent.x,extent.y);
    for(const auto& c:nearby){add(c,false);if(accepted.size()>=120)break;}
    draw->PopClipRect();
}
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
static int interactive(const fs::path& base,const fs::path& uiSmoke={},int smokePage=0,bool comparePreview=false,bool progressPreview=false) {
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
    const auto cities=loadCities(base);
    PlaceIndex places(base/"assets"/"places.bin");
    if(!uiSmoke.empty())s.showCities=true;
    Frame previous{}; bool valid=false,showPanel=true,dragging=false,fullscreen=false;
    int windowX=0,windowY=0,windowW=1440,windowH=900;bool wasMaximized=false;
    glm::dvec2 prevMouse{};
    auto last=Clock::now(); double renderMs=0;
    std::string status;int smokeFrames=0,page=std::clamp(smokePage,0,6);
    PathJob pt;bool comparisonCaptured=false,progressCaptured=false;int previewBatches=0;
    if(comparePreview){page=6;pt.mode=1;pt.spp=128;pt.start=Clock::now();}
    if(progressPreview){page=6;pt.mode=1;pt.width=2560;pt.height=1600;pt.spp=253;pt.directions=16;s.disk=false;pt.start=Clock::now();}
    while(!glfwWindowShouldClose(w)) {
        glfwPollEvents();
        int fw=0,fh=0;glfwGetFramebufferSize(w,&fw,&fh);
        if(fw<=0 || fh<=0){glfwWaitEvents();last=Clock::now();continue;}
        auto tick=Clock::now();double dt=std::min(0.1,std::chrono::duration<double>(tick-last).count());last=tick;
        if(pt.mode==0){if(s.live)s.utc=nowUTC(); else if(s.animate)s.utc+=dt*s.timeSpeed; s.cloudRotation=std::remainder(s.cloudRotation+s.cloudSpeed*dt*(s.animate?s.timeSpeed:1.0)/3600.0,360.0);}
        r.resizeWindow(fw,fh);
        ImGui_ImplVulkan_NewFrame();ImGui_ImplGlfw_NewFrame();ImGui::NewFrame();
        bool capture=false,saveHDR=false,changeFullscreen=false;
        if(!io.WantTextInput){
            if(ImGui::IsKeyPressed(ImGuiKey_U,false)||ImGui::IsKeyPressed(ImGuiKey_H,false))showPanel=!showPanel;
            if(ImGui::IsKeyPressed(ImGuiKey_F11,false))changeFullscreen=true;
        }
        if(pt.mode!=0 && pt.prepared && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_C,false))pt.view=1-pt.view;
        if(!io.WantTextInput && pt.mode==0){
            if(ImGui::IsKeyPressed(ImGuiKey_Escape,false)) dragging=false;

            if(ImGui::IsKeyPressed(ImGuiKey_0,false)||ImGui::IsKeyPressed(ImGuiKey_Keypad0,false))camera.setFlightMode(0);
            if(ImGui::IsKeyPressed(ImGuiKey_1,false))camera.setFlightMode(1);
            if(ImGui::IsKeyPressed(ImGuiKey_2,false))camera.setFlightMode(2);
            if(ImGui::IsKeyPressed(ImGuiKey_3,false))camera.setFlightMode(3);
            if(ImGui::IsKeyPressed(ImGuiKey_End,false))camera.rectify();
            if(ImGui::IsKeyPressed(ImGuiKey_X,false))camera.stop();
            camera.roll((double(ImGui::IsKeyDown(ImGuiKey_Q))-double(ImGui::IsKeyDown(ImGuiKey_E)))*dt*1.4);
        }
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,showPanel?ImVec2(8,8):ImVec2(0,0));
        ImGui::Begin("Grafun Earth",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus);
        if(showPanel){
            const float panelWidth=std::clamp(io.DisplaySize.x*0.26f,320.0f,380.0f);
            ImGui::BeginChild("controls",ImVec2(panelWidth,0),ImGuiChildFlags_Borders,
                ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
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
            if(ImGui::Button(pt.mode==0?tr("离线路径追踪","Offline path tracing"):tr("查看渲染进度","View render progress"),ImVec2(-1,30)))page=6;
            ImGui::Separator();
            const float bodyHeight=std::max(85.f,ImGui::GetContentRegionAvail().y-112.f);
            ImGui::BeginChild("settings_page",ImVec2(0,bodyHeight),ImGuiChildFlags_None);
            if(pt.mode!=0)page=6;
            switch(page){
                case 0: cameraPanel(camera,s,fullscreen,changeFullscreen);break;
                case 1: timePanel(s);break;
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
            if(!status.empty())ImGui::TextWrapped("%s",status.c_str());
            ImGui::EndChild();ImGui::SameLine();
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
        ImGui::BeginChild("viewport",ImVec2(0,0),ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        ImVec2 available=ImGui::GetContentRegionAvail();
        available.x=std::max(1.0f,available.x);available.y=std::max(1.0f,available.y);
        uint32_t rw=std::max(16,int(std::lround(available.x*io.DisplayFramebufferScale.x*s.scale)));
        uint32_t rh=std::max(16,int(std::lround(available.y*io.DisplayFramebufferScale.y*s.scale)));
        if(pt.mode!=0){rw=uint32_t(pt.width);rh=uint32_t(pt.height);}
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
        if(pt.mode==0 && s.showCities)drawCities(cities,places,camera,top,available);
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
        if(changeFullscreen){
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
        if((args.size()==3||args.size()==4)&&args[1]==L"--ui-smoke")return interactive(base,args[2],args.size()==4?std::stoi(args[3]):0);
        if(args.size()==2 && args[1]==L"--compare-preview")return interactive(base,{},6,true);
        if(args.size()==2 && args[1]==L"--progress-preview")return interactive(base,{},6,false,true);
        return cli?headless(base,args):interactive(base);
    } catch(const std::exception& e) {
        if(!base.empty()){std::ofstream log(base/"GrafunEarth_error.log");log<<e.what()<<"\n";}
        if(!cli)MessageBoxA(nullptr,e.what(),"Grafun Earth error",MB_ICONERROR);
        return 1;
    }
}
