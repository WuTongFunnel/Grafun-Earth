#include <cuda_runtime.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <fstream>
#include <string>
#include <stdexcept>
#include <cmath>
#define CHECK(x) do {auto e=(x); if(e!=cudaSuccess)throw std::runtime_error(std::string(#x)+": "+cudaGetErrorString(e));}while(0)
constexpr float R=6371.f, TOP=6471.f, PI=3.14159265358979323846f;
constexpr int AZ=48, BANDS=4, Z_PER=16, N=AZ*BANDS*Z_PER, BLOCK=256;
struct RGB {float x,y,z;};
__device__ RGB operator+(RGB a,RGB b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
__device__ RGB operator*(RGB a,float b){return {a.x*b,a.y*b,a.z*b};}
__device__ RGB operator*(RGB a,RGB b){return {a.x*b.x,a.y*b.y,a.z*b.z};}
__device__ float cl(float x,float a,float b){return fminf(fmaxf(x,a),b);}
__device__ RGB direct(cudaTextureObject_t t,cudaTextureObject_t oz,float mu,float h){
    const float horizon=-sqrtf(fmaxf(h*(2.f*R+h),0.0f))/(R+h);
    if(mu<horizon)return {0,0,0};
    float u=cl(0.5f*mu+0.5f,0.f,1.f),v=cl(h/100.f,0.f,1.f);
    float4 a=tex2D<float4>(t,u,v),b=tex2D<float4>(oz,u,v);
    return {expf(-a.x-a.w-b.x),expf(-a.y-a.w-b.y),expf(-a.z-a.w-b.z)};
}
__device__ float boundary(float u,float k){
    float d=u-k;return k+d*fabsf(d)/fmaxf(d<0?k:1.f-k,1.e-7f);
}
__device__ float gain(float tau){return tau<1e-3f?1.f-0.5f*tau:-expm1f(-tau)/tau;}
__device__ RGB ray(cudaTextureObject_t trans,cudaTextureObject_t ozone,cudaTextureObject_t multi,
                   float h,float mu,float solarMu,float az,int steps){
    float r=R+h, horiz=sqrtf(fmaxf(0.f,1.f-mu*mu)),sunX=sqrtf(fmaxf(0.f,1.f-solarMu*solarMu));
    float dx=horiz*cosf(az),dy=horiz*sinf(az);
    float c=cl(dx*sunX+mu*solarMu,-1.f,1.f);
    float b=r*mu,dist=-b+sqrtf(fmaxf(b*b+(TOP-r)*(TOP+r),0.f));
    float gc=(r-R)*(r+R),disc=b*b-gc;
    if(b<0.f&&disc>=0.f)dist=fminf(dist,gc/(-b+sqrtf(disc)));
    if(dist<=1e-6f)return {0,0,0};
    float closest=cl(-b/dist,0.f,1.f);
    float phaseR=3.f/(16.f*PI)*(1.f+c*c),g=0.76f,base=1.f+g*g-2.f*g*c;
    float phaseM=(1.f-g*g)/(4.f*PI*base*sqrtf(base));
    RGB T{1,1,1},L{0,0,0};
    float start=0.f;
    for(int j=1;j<=steps;j++){
      float end=dist*boundary(float(j)/steps,closest),ds=end-start,d=0.5f*(start+end);start=end;
      float px=dx*d,py=dy*d,pz=r+mu*d;
      float rr=sqrtf(px*px+py*py+pz*pz),hh=fmaxf(rr-R,0.f);
      float m=cl((px*sunX+pz*solarMu)/rr,-1.f,1.f);
      RGB sun=direct(trans,ozone,m,hh);sun={cl(sun.x,0.f,1.f),cl(sun.y,0.f,1.f),cl(sun.z,0.f,1.f)};
      float4 ms=tex2D<float4>(multi,cl(0.5f*m+0.5f,0.f,1.f),sqrtf(cl(hh/100.f,0.f,1.f)));
      ms.x=fmaxf(ms.x,0.f);ms.y=fmaxf(ms.y,0.f);ms.z=fmaxf(ms.z,0.f);float rayD=expf(-hh/8.f),mie=0.001998f*expf(-hh/1.2f);
      RGB rayleigh{0.005802f*rayD,0.013558f*rayD,0.0331f*rayD};
      float o=fmaxf(0.f,1.f-fabsf(hh-25.f)/15.f)/15.f;
      RGB tau{(rayleigh.x+mie+0.030056f*o)*ds,(rayleigh.y+mie+0.021862f*o)*ds,(rayleigh.z+mie+0.0021955f*o)*ds};
      RGB src=rayleigh*(sun*phaseR+RGB{ms.x,ms.y,ms.z})+(sun*phaseM+RGB{ms.x,ms.y,ms.z})*(0.92f*mie);
      L=L+T*src*RGB{gain(tau.x),gain(tau.y),gain(tau.z)}*ds;
      T=T*RGB{expf(-tau.x),expf(-tau.y),expf(-tau.z)};
    }
    return L;
}
__global__ void bake(cudaTextureObject_t trans,cudaTextureObject_t ozone,cudaTextureObject_t multi,RGB*out,RGB*hemi,int w,int h,int y,int steps){
    int x=blockIdx.x;float v=float(y)/(h-1),height=100.f*v*v,solarMu=2.f*float(x)/(w-1)-1.f;
    float horizon=-sqrtf(fmaxf(height*(2.f*R+height),0.f))/(R+height);
    float bounds[5]={-1.f,horizon,0.f,0.2f,1.f};
    RGB sum{0,0,0},upper{0,0,0};
    for(int i=threadIdx.x;i<N;i+=BLOCK){
      int band=i/(AZ*Z_PER),k=(i/AZ)%Z_PER,phi=i%AZ;
      float lo=bounds[band],hi=bounds[band+1];if(hi-lo<1e-8f)continue;
      // Quadratic coordinates put more directions near the tangent; exact
      // interval widths retain the solid angle of every direction.
      float a=float(k)/Z_PER,b=float(k+1)/Z_PER;
      if(band==0||band==1){a=1.f-(1.f-a)*(1.f-a);b=1.f-(1.f-b)*(1.f-b);}
      else if(band==2){a=a*a;b=b*b;}
      float mu=lo+0.5f*(a+b)*(hi-lo);
      float omega=(b-a)*(hi-lo)*(2.f*PI/AZ);
      float az=(phi+0.5f+(k%2)*0.5f)*2.f*PI/AZ;
      RGB l=ray(trans,ozone,multi,height,mu,solarMu,az,steps);
      sum=sum+l*omega;upper=upper+l*(omega*fmaxf(mu,0.f));
    }
    __shared__ RGB s[BLOCK],e[BLOCK];s[threadIdx.x]=sum;e[threadIdx.x]=upper;__syncthreads();
    for(int stride=BLOCK/2;stride>0;stride/=2){if(threadIdx.x<stride){s[threadIdx.x]=s[threadIdx.x]+s[threadIdx.x+stride];e[threadIdx.x]=e[threadIdx.x]+e[threadIdx.x+stride];}__syncthreads();}
    if(threadIdx.x==0){out[y*w+x]=s[0];hemi[y*w+x]=e[0];}
}
struct Tex {cudaArray_t array{};cudaTextureObject_t tex{};};
Tex load(const std::string& name,int w,int h,int channels){
    std::ifstream f(name,std::ios::binary);std::vector<float> raw(size_t(w)*h*channels);
    if(!f.read((char*)raw.data(),raw.size()*sizeof(float)))throw std::runtime_error("Missing "+name);
    std::vector<float4> p(size_t(w)*h);for(size_t i=0;i<p.size();i++)p[i]=make_float4(raw[i*channels],raw[i*channels+1],raw[i*channels+2],channels==4?raw[i*channels+3]:0);
    Tex o;auto d=cudaCreateChannelDesc<float4>();CHECK(cudaMallocArray(&o.array,&d,w,h));CHECK(cudaMemcpy2DToArray(o.array,0,0,p.data(),w*sizeof(float4),w*sizeof(float4),h,cudaMemcpyHostToDevice));
    cudaResourceDesc res{};res.resType=cudaResourceTypeArray;res.res.array.array=o.array;
    cudaTextureDesc td{};td.normalizedCoords=1;td.readMode=cudaReadModeElementType;td.filterMode=cudaFilterModeLinear;td.addressMode[0]=td.addressMode[1]=cudaAddressModeClamp;CHECK(cudaCreateTextureObject(&o.tex,&res,&td,nullptr));return o;
}
int main(int argc,char**argv){try{
    if(argc<6)throw std::runtime_error("usage: bake input_directory output width height steps");
    std::string p=argv[1],ot=argv[2];int w=atoi(argv[3]),h=atoi(argv[4]),steps=atoi(argv[5]);if(w<2||h<2||steps<8)throw std::runtime_error("dimensions");
    auto t=load(p+"/transmittance.bin",1024,1024,4),o=load(p+"/ozone.bin",1024,1024,3),m=load(p+"/multiscattering.bin",1024,512,3);
    RGB *dst,*hem;size_t bytes=size_t(w)*h*sizeof(RGB);CHECK(cudaMalloc(&dst,bytes));CHECK(cudaMalloc(&hem,bytes));
    for(int y=0;y<h;y++){bake<<<w,BLOCK>>>(t.tex,o.tex,m.tex,dst,hem,w,h,y,steps);CHECK(cudaGetLastError());CHECK(cudaDeviceSynchronize());if(y%16==0||y==h-1){printf("Row %d/%d\n",y+1,h);fflush(stdout);}}
    std::vector<RGB> out(size_t(w)*h),up(size_t(w)*h);CHECK(cudaMemcpy(out.data(),dst,bytes,cudaMemcpyDeviceToHost));CHECK(cudaMemcpy(up.data(),hem,bytes,cudaMemcpyDeviceToHost));
    for(size_t i=0;i<out.size();i++){auto a=out[i],b=up[i];if(!std::isfinite(a.x+a.y+a.z+b.x+b.y+b.z)||a.x+1e-6f<b.x||a.y+1e-6f<b.y||a.z+1e-6f<b.z||a.x<0||a.y<0||a.z<0){fprintf(stderr,"invalid spherical integral at %zu: sphere %g %g %g hemi %g %g %g\n",i,a.x,a.y,a.z,b.x,b.y,b.z);throw std::runtime_error("invalid spherical integral");}}
    std::ofstream f(ot,std::ios::binary);f.write((char*)out.data(),bytes);std::ofstream e(ot+".hemi",std::ios::binary);e.write((char*)up.data(),bytes);if(!f||!e)throw std::runtime_error("output write");
    for(int y: {0,h/2,h-1})for(int x: {w/4,w/2,3*w/4,w-1}){auto a=out[y*w+x],b=up[y*w+x];printf("x=%d y=%d sphere %.6f %.6f %.6f hemi %.6f %.6f %.6f\n",x,y,a.x,a.y,a.z,b.x,b.y,b.z);}
    printf("Done %dx%d, %d directions %d steps per ray\n",w,h,N,steps);return 0;
 }catch(const std::exception&e){fprintf(stderr,"%s\n",e.what());return 1;}}