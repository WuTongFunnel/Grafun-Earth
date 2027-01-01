#pragma once
#include "navigation.hpp"
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <climits>
#include <cmath>

struct CityLabel {
    glm::dvec3 n{};
    int population=0,capital=0,world=0,level=0,admin=0;
    std::string name,englishName,timeZone;
    const std::string& label(bool english)const{return english&&!englishName.empty()?englishName:name;}
};

// GeoNames geographic grid, 1 degree x 1 degree, with separately stored
// city/town/small-settlement tiers. Only visible-cap tiles are read from disk.
class PlaceIndex {
    struct Entry {uint64_t offset=0;uint32_t bytes=0,count=0;};
    static constexpr int tiles=360*180,levels=3;
    std::ifstream file;
    std::vector<Entry> entries;
    std::vector<CityLabel> active,visible;
    glm::dvec3 filterCenter{};
    double filterRadius=-1.0,filterGuard=0.0;
    int keyLat=1000,keyLon=1000,keyCap=-1,keyLevel=-2;
    uint32_t total=0;bool bilingual=false;
    uint64_t fileLength=0,readBytes=0;
    template<class T> bool read(T& x){return bool(file.read(reinterpret_cast<char*>(&x),sizeof(x)));}
    void loadTile(int x,int y,int level){
        const Entry& e=entries[(y*360+x)*levels+level];
        const size_t recordHeader=bilingual?17u:15u;
        if(!e.count||e.bytes<recordHeader||e.offset>fileLength||e.bytes>fileLength-e.offset)return;
        std::vector<char> block(e.bytes);
        file.clear();file.seekg(std::streamoff(e.offset));
        if(!file.read(block.data(),block.size()))return;
        readBytes+=e.bytes;
        size_t pos=0;
        for(uint32_t i=0;i<e.count && pos+recordHeader<=block.size();++i){
            float lon,lat;uint32_t pop;uint16_t nameBytes,englishBytes=0;uint8_t flags;
            std::memcpy(&lon,block.data()+pos,4);std::memcpy(&lat,block.data()+pos+4,4);
            std::memcpy(&pop,block.data()+pos+8,4);std::memcpy(&flags,block.data()+pos+12,1);
            std::memcpy(&nameBytes,block.data()+pos+13,2);
            if(bilingual)std::memcpy(&englishBytes,block.data()+pos+15,2);
            pos+=recordHeader;
            if(!nameBytes||nameBytes>512||englishBytes>512||pos+nameBytes+englishBytes>block.size())break;
            CityLabel c{};c.name.assign(block.data()+pos,nameBytes);pos+=nameBytes;
            if(englishBytes)c.englishName.assign(block.data()+pos,englishBytes);
            pos+=englishBytes;
            if(!std::isfinite(lon)||!std::isfinite(lat)||lat< -90||lat>90||lon< -180||lon>180)continue;
            const double a=glm::radians(double(lon)),b=glm::radians(double(lat));
            c.n={std::sin(a)*std::cos(b),std::sin(b),std::cos(a)*std::cos(b)};
            c.population=int(std::min(pop,uint32_t(INT_MAX)));
            c.capital=flags==2;c.admin=flags==1;c.level=level;
            active.push_back(std::move(c));
        }
    }
public:
    explicit PlaceIndex(const std::filesystem::path& path):file(path,std::ios::binary){
        if(!file)return;
        file.seekg(0,std::ios::end);auto end=file.tellg();
        if(end<0)return;fileLength=uint64_t(end);file.seekg(0);
        uint32_t magic=0,n=0;
        if(!read(magic)||!read(n)||!read(total)||(magic!=0x31504647u&&magic!=0x32504647u)||n!=tiles||total==0){total=0;return;}
        bilingual=magic==0x32504647u;
        entries.resize(tiles*levels);
        for(auto& e:entries)if(!read(e.offset)||!read(e.bytes)||!read(e.count)||e.offset>fileLength||e.bytes>fileLength-e.offset){entries.clear();total=0;return;}
    }
    bool available()const{return !entries.empty();}
    uint32_t totalPlaces()const{return total;}
    uint64_t queryReadBytes()const{return readBytes;}
    const std::vector<CityLabel>& filter(const nav::Camera& camera,double theta){
        const glm::dvec3 center=glm::normalize(camera.position());
        if(filterRadius>=0.0 && theta<=filterRadius-filterGuard*0.5 && glm::dot(center,filterCenter)>=std::cos(filterGuard*0.5))return visible;
        filterCenter=center;filterGuard=std::max(glm::radians(0.005),theta*0.20);filterRadius=std::min(glm::pi<double>(),theta+filterGuard);
        double limit=std::cos(filterRadius);visible.clear();
        for(const auto& c:active)if(glm::dot(c.n,center)>=limit)visible.push_back(c);
        return visible;
    }
    const std::vector<CityLabel>& query(const nav::Camera& camera,double viewportWidth,double viewportHeight){
        if(!available()||viewportHeight<=0.0)return visible;
        double tanFov=std::tan(glm::radians(camera.fovY)*0.5);
        double half=camera.orthographic()?camera.orthoHalfHeight():camera.altitude()*tanFov;
        double kmPerPixel=2.0*half/viewportHeight;
        int tier=kmPerPixel>1.5?-1:kmPerPixel>0.50?0:kmPerPixel>0.10?1:2;
        if(tier<0){if(keyLevel!=-1){active.clear();visible.clear();filterRadius=-1.0;keyLevel=-1;readBytes=0;}return visible;}
        double theta=camera.orthographic()?std::asin(std::clamp(half*std::hypot(1.0,viewportWidth/viewportHeight)/nav::radiusKm,0.0,1.0))
            :std::acos(std::clamp(nav::radiusKm/(nav::radiusKm+camera.altitude()),0.0,1.0));
        if(!camera.orthographic()&&!camera.freeFlight&&!camera.surfaceView()){
            // The map camera points at the planet center. Its diagonal
            // ray bounds the exact visible surface cap when all corners hit.
            const double r=nav::radiusKm+camera.altitude();
            const double alpha=std::atan(tanFov*std::hypot(1.0,viewportWidth/viewportHeight));
            const double impact=r*std::sin(alpha);
            if(impact<nav::radiusKm){
                const double t=(r*r-nav::radiusKm*nav::radiusKm)/(r*std::cos(alpha)+std::sqrt(nav::radiusKm*nav::radiusKm-impact*impact));
                theta=std::atan2(t*std::sin(alpha),r-t*std::cos(alpha));
            }
        }
        // Two-degree guard band means motion within the same tile never
        // invalidates the visible set. For free flight the entire horizon
        // cap is conservative even when looking sideways.
        int cap=std::min(180,int(std::ceil(glm::degrees(theta)+2.0)));
        int lat=std::clamp(int(std::floor(camera.latitude())),-90,89);
        int lon=std::clamp(int(std::floor(camera.longitude())),-180,179);
        if(keyLat==lat&&keyLon==lon&&keyCap==cap&&keyLevel==tier)return filter(camera,theta);
        keyLat=lat;keyLon=lon;keyCap=cap;keyLevel=tier;active.clear();visible.clear();filterRadius=-1.0;readBytes=0;
        int latLo=std::max(-90,lat-cap),latHi=std::min(89,lat+cap);
        int lonRadius=180;
        if(lat-cap>-90&&lat+cap<90&&cap<90){
            double q=std::sin(glm::radians(double(cap)))/std::max(1e-8,std::cos(glm::radians(double(lat))));
            lonRadius=std::min(180,int(std::ceil(glm::degrees(std::asin(std::clamp(q,0.0,1.0)))))+1);
        }
        for(int y=latLo;y<=latHi;y++){
            for(int j=-lonRadius;j<=lonRadius && j<360-lonRadius;j++){
                int x=((lon+j+180)%360+360)%360;
                for(int t=0;t<=tier;t++)loadTile(x,y+90,t);
            }
        }
        std::stable_sort(active.begin(),active.end(),[](const CityLabel& a,const CityLabel& b){
            if(a.capital!=b.capital)return a.capital>b.capital;
            if(a.level!=b.level)return a.level<b.level;
            if(a.population!=b.population)return a.population>b.population;
            return a.admin>b.admin;
        });
        return filter(camera,theta);
    }
};