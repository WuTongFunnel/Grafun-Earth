#include "frame.glsl"
layout(std430,binding=20) readonly buffer EnvironmentState { vec4 environment; vec4 lunarCenter; } gfEnv;
layout(binding=2) uniform sampler2D earthMap;
layout(binding=3) uniform sampler2D skyMap;
#ifdef REALTIME
layout(binding=4) uniform sampler2D transmittanceLUT;
layout(binding=5) uniform sampler2D ozoneLUT;
layout(binding=6) uniform sampler2D multiLUT;
layout(binding=7) uniform sampler2D irradianceLUT;
layout(binding=10) uniform sampler2D viewScatterLUT;
layout(binding=11) uniform sampler2D viewTransLUT;
layout(binding=12) uniform sampler2D cloudMap;
layout(binding=13) uniform sampler2D moonMap;
layout(binding=23) uniform sampler2D moonHeightMap;
layout(binding=22) uniform sampler2D cityCloudLUT;
#endif

const float PI=3.141592653589793, R=6371.0, ATM=6471.0, SUN_ANGLE=0.00465;
const vec3 SUN_POWER=vec3(PI);
#define sunDir (pc.sun.xyz)
#define roughness (pc.sun.w)
#define maxDepth (pc.quality.x)
#define sphereSamples (abs(pc.quality.y))
#define rtSteps (pc.quality.z)
#define diskSun (pc.quality.w!=0)
#ifdef OFFLINE
vec3 ptDecodeMoon(){
    vec2 uv=unpackUnorm2x16(pc.pass.z);
    float lon=(uv.x*2.0-1.0)*PI,lat=(uv.y-0.5)*PI;
    return vec3(sin(lon)*cos(lat),sin(lat),cos(lon)*cos(lat));
}
#define moonDir (normalize(gfEnv.lunarCenter.xyz))
#else
#define moonDir (normalize(gfEnv.lunarCenter.xyz))
#endif
#define moonIrradiance (uintBitsToFloat(pc.pass.w))

float random01(inout uint state) {
    state = state * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float(((word >> 22u) ^ word) >> 8u) * (1.0 / 16777216.0);
}

// Impact parameter is stable even for long, tangential rays. Use the
// product of roots to recover the small root near the ground.
vec2 sphereRoots(vec3 ro,vec3 rd,float radius) {
    float b = -dot(ro, rd);
    float impact = length(cross(ro, rd));
    if (impact > radius) return vec2(-1);
    float d = sqrt((radius - impact) * (radius + impact));
    vec2 t = vec2(b-d, b+d);
    if (abs(t.x) < 64.0 && t.y > 128.0) {
        float r = length(ro);
        t.x = (r-radius) * (r+radius) / t.y;
    }
    return t;
}

bool isOrtho(){return pc.eye.w<0.0;}
float pixelAngle() {
    float tanFov=pc.eye.w;
    if(isOrtho()){
        float r=length(pc.eye.xyz);
        tanFov=-pc.eye.w/max(sqrt(max(0.0,(r-R)*(r+R))),0.001);
    }
    return 2.0*tanFov/float(imageSize(hdrImage).y);
}
float pixelFootprint(float distanceKm){
    return isOrtho()?(-2.0*pc.eye.w/float(imageSize(hdrImage).y)):pixelAngle()*distanceKm;
}
float longitude(vec3 n) {
    return dot(n.xz,n.xz) < 1e-14 ? 0.0 : atan(n.x,n.z);
}
vec2 gfCloudUV(vec3 n){
    // Rotate only the texture coordinates, never the world-space surface
    // normal or the solar/moon direction. Positive angle advects east.
    return vec2(0.5+(longitude(n)-gfEnv.environment.x)/(2.0*PI),0.5-asin(clamp(n.y,-1.0,1.0))/PI);
}
vec4 surfaceMap(vec3 n,float distKm) {
    // Grafun stores the southern hemisphere first with westward U.
    vec2 uv = vec2(0.25 - longitude(n)/(2.0*PI), 0.5 + asin(clamp(n.y,-1.0,1.0))/PI);
    float footprint = float(textureSize(earthMap,0).x)*pixelFootprint(distKm) / (2.0*PI*R);
    float lod = max(0.0,log2(max(footprint,0.01))-0.65);
    vec4 texel=textureLod(earthMap,uv,lod);
    return vec4(0.88 * pow(texel.rgb,vec3(2.2)),texel.a);
}
vec3 surfaceAlbedo(vec3 n,float distKm) {
    return surfaceMap(n,distKm).rgb;
}
float oceanMask(vec3 albedo) {
    return 1.0-smoothstep(0.0048,0.0072,dot(albedo,vec3(0.2126,0.7152,0.0722)));
}

vec3 galaxy(vec3 d) {
    // Log8 is decoded on upload, before mip generation and interpolation.
    // Earth-fixed to equatorial J2000, with sidereal rotation and precession.
    vec4 qSky = pc.display;
    vec3 j2000 = d + 2.0*cross(qSky.xyz,cross(qSky.xyz,d)+qSky.w*d);
    vec3 s = j2000.xzy;
    float ra = dot(s.xz,s.xz)>1e-14 ? atan(s.z,s.x) : 0.0;
    vec2 uv = vec2(0.5-ra/(2.0*PI),acos(clamp(s.y,-1.0,1.0))/PI);
    float q=dot(s,vec3(2.778019,-1.381006,0.716911));
    float gain=1.329386-0.568560*exp(-q*q);
    float lod=max(0.0,log2(float(textureSize(skyMap,0).x)*pixelAngle()/(2.0*PI))-0.6);
    // Grafun catalog radiometry, relative to the scene's normal solar irradiance.
    const float physicalScale=(PI/127500.0)*(101e-6/0.004620242857);
    return textureLod(skyMap,uv,lod).rgb * (gain*physicalScale*pc.right.w);
}

// Oxygen emission at 557.7 and 630 nm. The high and low limbs of the ray
// are integrated independently so the renderer can attenuate the far limb.
float shellIntegral(vec3 ro,vec3 rd,float stop,float peak,float sigma) {
    vec2 outer=sphereRoots(ro,rd,R+peak+2.0*sigma);
    float a=max(outer.x,0.0), b=min(outer.y,stop);
    if (a>=b) return 0.0;
    vec2 inner=sphereRoots(ro,rd,R+peak-2.0*sigma);
    const vec4 X=vec4(-0.86113631,-0.33998104,0.33998104,0.86113631);
    const vec4 W=vec4(0.34785485,0.65214515,0.65214515,0.34785485);
    float integral=0.0;
    for(int i=0;i<2;++i) {
        float lo = i==0 ? a : max(a,inner.y);
        float hi = i==0 ? min(b,inner.x) : b;
        if(hi<=lo) continue;
        float halfLen=(hi-lo)*0.5;
        for(int j=0;j<4;++j) {
            vec3 p=ro+rd*((lo+hi)*0.5+halfLen*X[j]);
            float x=(length(p)-R-peak)/sigma;
            integral+=W[j]*halfLen*exp(-0.5*x*x);
        }
    }
    return integral/(sigma*2.392576);
}
 // Procedural optically thin aurora in a tilted geomagnetic oval. Emission
 // near 110 km (green), 220 km (red), and 95 km (blue/violet). This is a
 // visual approximation of auroral radiance, not a live space-weather model.
vec3 gfAuroraDensity(vec3 p){
    float r=length(p),h=r-R;vec3 n=p/r;
    float night=1.0-smoothstep(-0.15,-0.015,dot(n,sunDir));
    if(night<=0.0)return vec3(0.0);
    const vec3 axis=vec3(-0.14845,0.98686,0.04499);
    float magnetic=dot(n,axis);
    if(abs(magnetic)<0.86||abs(magnetic)>0.985)return vec3(0.0);
    vec3 a=normalize(cross(vec3(0,0,1),axis)),b=cross(axis,a);
    float phi=atan(dot(n,b),dot(n,a)),t=gfEnv.environment.z;
    float colat=acos(clamp(abs(magnetic),0.0,1.0));
    float center=0.385+0.035*sin(2.0*phi+0.4*t)+0.025*sin(5.0*phi+0.6*t)
        +0.011*sin(13.0*phi-0.35*t)+0.006*sin(37.0*phi+t);
    float width=0.012+0.009*(0.5+0.5*sin(3.0*phi+0.25*t));
    float x=(colat-center)/width;
    float secondary=(colat-center-0.035-0.017*sin(7.0*phi-0.5*t))/(width*0.65);
    float curtain=exp(-0.5*x*x)+0.38*exp(-0.5*secondary*secondary);
    float folds=0.20+0.80*pow(clamp(0.5+0.21*sin(47.0*phi+2.3*sin(9.0*phi+t)+0.4*t)
           +0.17*sin(73.0*phi-0.3*t)+0.12*sin(109.0*phi+0.8*t),0.0,1.0),2.0);
    float sectors=0.5+0.23*sin(3.0*phi-0.7*t)+0.17*sin(7.0*phi+1.1)+0.10*sin(11.0*phi+0.5*t);
    float sector=0.08+0.92*smoothstep(0.18,0.72,sectors);
    vec3 z=(vec3(h)-vec3(220.0,112.0,98.0))/vec3(42.0,17.0,12.0);
    vec3 bands=exp(-0.5*z*z)/vec3(105.0,42.6,30.1);
    // RGB radiance relative to solar normal irradiance PI, normalized
    // approximately over shell height, so tangential rays brighten naturally.
    return night*curtain*folds*sector*(bands.x*vec3(0.42,0.008,0.012)
           +bands.y*vec3(0.055,1.0,0.24)+bands.z*vec3(0.09,0.025,0.28))*3.0e-6;
}
vec3 gfAurora(vec3 ro,vec3 rd,float stop){
    if(gfEnv.environment.y<=0.0||stop<=0.0)return vec3(0.0);
    vec2 outer=sphereRoots(ro,rd,R+310.0),inner=sphereRoots(ro,rd,R+82.0);
    float a=max(outer.x,0.0),b=min(outer.y,stop);
    if(b<=a)return vec3(0.0);
    vec3 S=vec3(0);
    for(int k=0;k<2;k++){
        float lo=k==0?a:max(a,inner.y),hi=k==0?min(b,inner.x):b;
        if(hi<=lo)continue;
        const int N=10;
        float ds=(hi-lo)/float(N);
        for(int i=0;i<N;i++){
            float t=lo+(float(i)+0.5)*ds;
            S+=gfAuroraDensity(ro+t*rd)*ds;
        }
    }
    return S*gfEnv.environment.y;
}
vec3 airglow(vec3 ro,vec3 rd,float tMax) {
    if(tMax<=0.0)return vec3(0);
    vec3 aurora=gfAurora(ro,rd,tMax);
    if(pc.up.w<=0.0)return aurora;
    float green=shellIntegral(ro,rd,tMax,96.0,8.0);
    float red=shellIntegral(ro,rd,tMax,250.0,52.5);
    // Original Grafun CIE calibration, rescaled from sunk to SUN_POWER=PI.
    const float Em557=0.889039109854*(48.35e-6*PI/127500.0)/0.879708068871;
    const float Em630=0.972681096997*(2.72e-6*PI/127500.0)/0.247217951190;
    const mat3 xyzToRGB=mat3(3.2406,-0.9689,0.0557,-1.5372,1.8758,-0.2040,-0.4986,0.0415,1.0570);
    vec3 XYZ=Em557*green*vec3(0.5566,0.9973,0.0047)+Em630*red*vec3(0.6424,0.2650,0.0);
    return aurora+pc.up.w*max(xyzToRGB*XYZ,vec3(0.0));
}
#include "sea.glsl"
#ifdef REALTIME

// Grafun's lunar phase-dependent Hapke surface response with its native atlas.
vec3 gfMoonDisc(vec3 ro,vec3 rd,out float cover,out float hitT) {
    cover=0.0;hitT=-1.0;
    vec3 center=gfEnv.lunarCenter.xyz;
    float radius=gfEnv.lunarCenter.w;
    vec3 rel=ro-center;
    float along=-dot(rel,rd);
    vec3 perp=cross(rd,cross(rel,rd));
    float impact=length(perp);
    bool inside=length(rel)<radius;
    if(along<=0.0&&!inside)return vec3(0);
    float aa=0.0;
#ifndef OFFLINE
    aa=max(0.5*pixelFootprint(max(along,0.001)),0.00001);
#endif
    if(impact>radius+aa)return vec3(0);
    float halfChord=sqrt(max(0.0,(radius-impact)*(radius+impact)));
    hitT=inside?along+halfChord:along-halfChord;
    if(hitT<0.0){hitT=-1.0;return vec3(0);}
    cover=aa>0.0?1.0-smoothstep(max(0.0,radius-aa),radius+aa,impact):1.0;
    vec3 n=normalize(perp+(inside?1.0:-1.0)*rd*halfChord);
    // Synchronous rotation: the prime lunar face points at Earth's center,
    // not at the camera. A stable north-up approximation omits libration.
    vec3 z=-normalize(center);
    vec3 x=cross(vec3(0,1,0),z);
    if(dot(x,x)<1e-8)x=cross(vec3(1,0,0),z);
    x=normalize(x);vec3 y=cross(z,x);
    vec3 local=vec3(dot(n,x),dot(n,y),dot(n,z));
    float lon=longitude(local),lat=asin(clamp(local.y,-1.0,1.0));
    vec2 uv=vec2(lon/(2.0*PI)+0.5,0.5-lat/PI);
    float lod=max(0.0,log2(max(float(textureSize(moonMap,0).x)*pixelFootprint(max(hitT,0.001))/(2.0*PI*radius),0.01)));
    vec3 albedo=textureLod(moonMap,uv,lod).rgb*0.27+0.08;
    // Use the original Grafun displacement-map derivatives to perturb the
    // sphere normal, with distance-adaptive mip filtering to avoid aliasing.
    float hlod=clamp(lod,0.0,float(textureQueryLevels(moonHeightMap)-1));
    vec2 eps=exp2(hlod)/vec2(textureSize(moonHeightMap,0));
    float h0=textureLod(moonHeightMap,uv,hlod).r/radius;
    float hu=(textureLod(moonHeightMap,uv+vec2(eps.x,0),hlod).r/radius-h0)/eps.x;
    float hv=(textureLod(moonHeightMap,uv+vec2(0,eps.y),hlod).r/radius-h0)/eps.y;
    float cl=cos(lat),sl=sin(lat),co=cos(lon),si=sin(lon);
    vec3 du=(1.0+h0)*vec3(cl*co,0,-cl*si)*(2.0*PI)+hu*local;
    vec3 dv=(1.0+h0)*vec3(sl*si,-cl,sl*co)*PI+hv*local;
    vec3 bump=cross(dv,du);
    if(dot(bump,bump)>1e-12){bump=normalize(bump);n=normalize(x*bump.x+y*bump.y+z*bump.z);}
    float nl=max(dot(n,sunDir),0.0),nv=max(dot(n,-rd),0.0);
    float c=clamp(dot(sunDir,-rd),-1.0,1.0);
    float phase=acos(c);float B=0.8/(1.0+sin(phase*0.5)/(0.015*max(cos(phase*0.5),1e-6)));
    const float g=-0.35;
    float t=1+g*g-2*g*c;float P=(1-g*g)/(t*sqrt(t));
    return cover*SUN_POWER*albedo*(nl/max(nl+nv,1e-6))*(P+B)/(4.0*PI);
}
vec3 gfMoonBackground(vec3 ro,vec3 rd){float cover,dist;vec3 moon=gfMoonDisc(ro,rd,cover,dist);return (galaxy(rd)+solarRadiance(rd))*(1.0-cover)+moon;}
#endif
vec3 cameraOrigin(ivec2 coord,vec2 offset){
    if(!isOrtho())return pc.eye.xyz;
    vec2 size=vec2(imageSize(hdrImage));
    vec2 plane=(2.0*(vec2(coord)+offset)-size)*(-pc.eye.w)/size.y;
    return pc.eye.xyz+plane.x*pc.right.xyz-plane.y*pc.up.xyz;
}
vec3 cameraRay(ivec2 coord,vec2 offset) {
    if(isOrtho())return normalize(pc.forward.xyz);
    vec2 size=vec2(imageSize(hdrImage));
    vec2 plane=(2.0*(vec2(coord)+offset)-size)*pc.eye.w/size.y;
    return normalize(pc.forward.xyz+plane.x*pc.right.xyz-plane.y*pc.up.xyz);
}

