#pragma once
#include "image.hpp"
#include <windows.h>
#include <winhttp.h>
#include <objbase.h>
#include <chrono>
#include <ctime>
#include <fstream>
#include <filesystem>
#include <future>
#include <atomic>
#include <memory>
#include <string>
#include <stdexcept>
#include <vector>
namespace livecloud {
namespace fs=std::filesystem;
struct Handle { HINTERNET h{}; ~Handle(){if(h)WinHttpCloseHandle(h);} };
struct Result { Pixels pixels{}; std::wstring etag; std::time_t received=0,checked=0; std::string status; bool ok=false; };
inline std::wstring header(HINTERNET request,DWORD which) {
    DWORD size=0;WinHttpQueryHeaders(request,which,WINHTTP_HEADER_NAME_BY_INDEX,nullptr,&size,WINHTTP_NO_HEADER_INDEX);
    if(!size||size>4096)return {};std::wstring out(size/sizeof(wchar_t),L'\0');
    if(!WinHttpQueryHeaders(request,which,WINHTTP_HEADER_NAME_BY_INDEX,out.data(),&size,WINHTTP_NO_HEADER_INDEX))return {};
    while(!out.empty()&&out.back()==L'\0')out.pop_back();return out;
}
inline Result loadCached(const fs::path& base){
    Result r;const auto dir=base/"cloud-cache";
    std::wifstream info(dir/"clouds.info");
    if(info){std::getline(info,r.etag);info>>r.received;if(!(info>>r.checked))r.checked=r.received;}
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    struct Com{HRESULT hr;~Com(){if(SUCCEEDED(hr))CoUninitialize();}} guard{com};
    try{if(FAILED(com))throw std::runtime_error("Image decoder initialization failed");r.pixels=loadCloudMap(dir/"clouds.jpg");r.ok=true;r.status="Loaded local cloud cache";}
    catch(const std::exception& e){r.status=e.what();}
    return r;
}
inline Result fetch(const fs::path& base,bool needPixels,bool force=false,std::shared_ptr<std::atomic_bool> cancel={}){
    Result result;const auto dir=base/"cloud-cache",cache=dir/"clouds.jpg",temp=dir/"clouds.pending.jpg",meta=dir/"clouds.info";
    std::time_t oldReceived=0;std::wstring oldTag;bool cached=false;
    {std::wifstream m(meta);if(m){std::getline(m,oldTag);m>>oldReceived;}cached=fs::exists(cache);}
    result.received=oldReceived;result.etag=oldTag;
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    struct Com { HRESULT hr;~Com(){if(SUCCEEDED(hr))CoUninitialize();} } guard{com};
    try{
        if(FAILED(com))throw std::runtime_error("Image decoder initialization failed");
        fs::create_directories(dir);
        Handle session{WinHttpOpen(L"Grafun Earth Cloud Map/1.0",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0)};
        if(!session.h)throw std::runtime_error("HTTPS session failed");
        WinHttpSetTimeouts(session.h,4000,5000,5000,8000);
        Handle connection{WinHttpConnect(session.h,L"clouds.matteason.co.uk",INTERNET_DEFAULT_HTTPS_PORT,0)};
        if(!connection.h)throw std::runtime_error("Cloud server connection failed");
        Handle request{WinHttpOpenRequest(connection.h,L"GET",L"/images/8192x4096/clouds.jpg",nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE)};
        if(!request.h)throw std::runtime_error("Cloud request failed");
        DWORD redirects=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;WinHttpSetOption(request.h,WINHTTP_OPTION_REDIRECT_POLICY,&redirects,sizeof(redirects));
        if(cached&&!force&&!oldTag.empty()&&oldTag.find_first_of(L"\r\n")==std::wstring::npos){
            const auto h=L"If-None-Match: "+oldTag;
            WinHttpAddRequestHeaders(request.h,h.c_str(),DWORD(-1),WINHTTP_ADDREQ_FLAG_ADD);
        }
        if(!WinHttpSendRequest(request.h,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)||!WinHttpReceiveResponse(request.h,nullptr))
            throw std::runtime_error("Cloud HTTPS download failed: "+std::to_string(GetLastError()));
        DWORD code=0,len=sizeof(code);
        if(!WinHttpQueryHeaders(request.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&code,&len,WINHTTP_NO_HEADER_INDEX))throw std::runtime_error("Cloud response invalid");
        if(code==304&&cached){
            if(needPixels)result.pixels=loadCloudMap(cache);
            result.checked=std::time(nullptr);
            std::wofstream m(meta,std::ios::trunc);m<<oldTag<<L"\n"<<oldReceived<<L"\n"<<result.checked<<L"\n";
            result.ok=true;result.status="Already up to date";return result;
        }
        if(code!=200)throw std::runtime_error("Cloud server HTTP "+std::to_string(code));
        const auto type=header(request.h,WINHTTP_QUERY_CONTENT_TYPE);
        if(type.find(L"image/jpeg")==std::wstring::npos)throw std::runtime_error("Unexpected cloud image format");
        std::vector<uint8_t> bytes;bytes.reserve(6*1024*1024);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(120);
        uint8_t buffer[65536];
        for(;;){
            if(cancel&&cancel->load())throw std::runtime_error("Cloud download cancelled");
            if(std::chrono::steady_clock::now()>deadline)throw std::runtime_error("Cloud download timed out");
            DWORD got=0;if(!WinHttpReadData(request.h,buffer,sizeof(buffer),&got))throw std::runtime_error("Cloud download interrupted");
            if(!got)break;
            if(bytes.size()+got>24*1024*1024)throw std::runtime_error("Cloud image exceeds size limit");
            bytes.insert(bytes.end(),buffer,buffer+got);
        }
        if(bytes.size()<1024||bytes[0]!=0xff||bytes[1]!=0xd8||bytes[bytes.size()-2]!=0xff||bytes.back()!=0xd9)throw std::runtime_error("Incomplete JPEG");
        {std::ofstream f(temp,std::ios::binary|std::ios::trunc);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());if(!f)throw std::runtime_error("Cannot cache cloud image");}
        result.pixels=loadCloudMap(temp);
        if(!MoveFileExW(temp.c_str(),cache.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("Cannot replace cloud cache");
        result.etag=header(request.h,WINHTTP_QUERY_ETAG);result.received=std::time(nullptr);result.checked=result.received;
        {std::wofstream m(meta,std::ios::trunc);m<<result.etag<<L"\n"<<result.received<<L"\n"<<result.checked<<L"\n";}
        result.ok=true;result.status="Updated";return result;
    }catch(const std::exception& e){
        std::error_code ec;fs::remove(temp,ec);
        result.pixels={};result.status=e.what();result.received=oldReceived;result.etag=oldTag;
        if(needPixels&&cached&&SUCCEEDED(com)){try{result.pixels=loadCloudMap(cache);result.status+="; using cached map";}catch(...){}}
        return result;
    }
}
} // namespace livecloud
