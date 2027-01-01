#pragma once
#include "navigation.hpp"
#include "live_clouds.hpp"
#include <sstream>
#include <iomanip>
namespace iss {
namespace fs=std::filesystem;
struct Result {nav::IssElements elements{};bool ok=false;std::string status;};
inline bool checksum(const std::string& l){
    if(l.size()<69||l[68]<'0'||l[68]>'9')return false;
    int sum=0;for(size_t i=0;i<68;++i){char c=l[i];if(c>='0'&&c<='9')sum+=c-'0';else if(c=='-')++sum;}
    return sum%10==l[68]-'0';
}
inline Result parse(const std::string& text){
    Result r;try{
        std::istringstream ss(text);std::string line,l1,l2;
        while(std::getline(ss,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(line.rfind("1 25544",0)==0)l1=line;else if(line.rfind("2 25544",0)==0)l2=line;}
        if(!checksum(l1)||!checksum(l2))throw std::runtime_error("Invalid ISS TLE/checksum");
        const int yy=std::stoi(l1.substr(18,2)),year=yy>=57?1900+yy:2000+yy;
        const double day=std::stod(l1.substr(20,12));
        std::tm date{};date.tm_year=year-1900;date.tm_mon=0;date.tm_mday=1;
        auto& e=r.elements;e.epoch=double(_mkgmtime64(&date))+(day-1.)*86400.;
        e.inclination=std::stod(l2.substr(8,8));e.node=std::stod(l2.substr(17,8));e.eccentricity=std::stod("0."+l2.substr(26,7));
        e.perigee=std::stod(l2.substr(34,8));e.anomaly=std::stod(l2.substr(43,8));e.meanMotion=std::stod(l2.substr(52,11));
        if(!std::isfinite(e.epoch)||day<1||day>=367||!(e.meanMotion>14&&e.meanMotion<17)||!(e.eccentricity>=0&&e.eccentricity<.02)||
            !(e.inclination>50&&e.inclination<53)||!(e.node>=0&&e.node<360)||!(e.perigee>=0&&e.perigee<360)||!(e.anomaly>=0&&e.anomaly<360))
            throw std::runtime_error("ISS orbital elements outside expected range");
        r.ok=true;
    }catch(const std::exception& ex){r.status=ex.what();}
    return r;
}
inline Result loadCached(const fs::path& base){
    std::ifstream f(base/"iss-orbit.tle",std::ios::binary);
    if(!f)return {};
    std::string data(4096,'\0');f.read(data.data(),data.size());data.resize(size_t(f.gcount()));
    auto r=parse(data);if(r.ok)r.status="Cached orbital elements";return r;
}
inline Result fetch(const fs::path& base){
    try{
        livecloud::Handle session{WinHttpOpen(L"Grafun Earth ISS/1.0",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0)};
        if(!session.h)throw std::runtime_error("ISS session failed");
        WinHttpSetTimeouts(session.h,3000,3000,3000,5000);
        livecloud::Handle connection{WinHttpConnect(session.h,L"celestrak.org",INTERNET_DEFAULT_HTTPS_PORT,0)};
        if(!connection.h)throw std::runtime_error("ISS connection failed");
        livecloud::Handle request{WinHttpOpenRequest(connection.h,L"GET",L"/NORAD/elements/gp.php?CATNR=25544&FORMAT=TLE",nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE)};
        if(!request.h)throw std::runtime_error("ISS request failed");
        DWORD redirects=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;WinHttpSetOption(request.h,WINHTTP_OPTION_REDIRECT_POLICY,&redirects,sizeof(redirects));
        if(!WinHttpSendRequest(request.h,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)||!WinHttpReceiveResponse(request.h,nullptr))
            throw std::runtime_error("ISS HTTPS download failed: "+std::to_string(GetLastError()));
        DWORD code=0,len=sizeof(code);if(!WinHttpQueryHeaders(request.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&code,&len,WINHTTP_NO_HEADER_INDEX)||code!=200)
            throw std::runtime_error("ISS HTTP "+std::to_string(code));
        std::string data;char buf[512];
        for(;;){DWORD got=0;if(!WinHttpReadData(request.h,buf,sizeof(buf),&got))throw std::runtime_error("ISS read failed");if(!got)break;if(data.size()+got>4096)throw std::runtime_error("ISS response too large");data.append(buf,got);}
        auto r=parse(data);if(!r.ok)return r;
        const auto cached=loadCached(base);
        if(cached.ok&&cached.elements.epoch>r.elements.epoch){r=cached;r.status="Cached elements are newer";return r;}
        const auto tmp=base/"iss-orbit.pending.tle",path=base/"iss-orbit.tle";
        {std::ofstream out(tmp,std::ios::binary|std::ios::trunc);out.write(data.data(),data.size());if(!out){r.status="Updated; cache write failed";return r;}}
        if(!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))r.status="Updated; cache replacement failed";
        else r.status="Updated from CelesTrak";
        return r;
    }catch(const std::exception& ex){Result r;r.status=ex.what();return r;}
}
}