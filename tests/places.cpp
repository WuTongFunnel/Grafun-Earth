#include "../src/places.hpp"
#include <iostream>
#include <cstdlib>
int main(int argc,char** argv){
    if(argc!=2)return 1;
    PlaceIndex places(argv[1]);if(!places.available()||places.totalPlaces()<1000000)return 2;
    nav::Camera c;c.fovY=90.0;c.reset(116.4,39.9,14000);
    if(!places.query(c,2560,1600).empty())return 3;
    c.setAltitude(200);auto town=places.query(c,2560,1600);
    std::cout<<"Town-scale candidates: "<<town.size()<<", read "<<places.queryReadBytes()<<" bytes\n";
    if(town.empty()||std::any_of(town.begin(),town.end(),[](const CityLabel& p){return p.level==2;}))return 4;
    c.reset(115.15,36.28,10);const auto& close=places.query(c,2560,1600);
    size_t villages=std::count_if(close.begin(),close.end(),[](const CityLabel& p){return p.level==2;});
    std::cout<<"Close candidates: "<<close.size()<<", villages: "<<villages<<", bytes: "<<places.queryReadBytes()<<"\n";
    if(villages==0)return 5;
    size_t translated=std::count_if(close.begin(),close.end(),[](const CityLabel& p){return p.label(true)!=p.label(false);});
    std::cout<<"Bilingual nearby names: "<<translated<<'\n';
    if(translated==0)return 7;
    c.orthographicMap=true;c.setAltitude(0.05);places.query(c,2560,1600);
    c.reset(-179.8,65,1);places.query(c,2560,1600);c.reset(179.8,65,1);places.query(c,2560,1600);
    std::cout<<"Global populated places: "<<places.totalPlaces()<<'\n';
    return 0;
}