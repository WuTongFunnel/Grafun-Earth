// Vulkan adaptation of Grafun's composite7, bloom and camera cache.
layout(std430,binding=14) buffer CameraState {
    uint bins[64];
    uint planetBins[64];
    float pendingLog;
    float activeLog;
    uint initialized;
    uint reserved;
    vec4 sunLens;
    vec4 moonLens;
} cameraState;
const float CAM_PI=3.141592653589793;
const int CAM_AUTO=1, CAM_BLOOM=2, CAM_HALO=4, CAM_WIDE=8, CAM_PLANET=16;
vec2 gfMeterRange() {
    const float meterScale=CAM_PI*0.36;
    bool wide=(pc.quality.x&CAM_WIDE)!=0;
    return log2(vec2(meterScale*(wide?1e-9:1e-5),meterScale*(wide?999.0:1.0)));
}
float gfExposure() {
    return (pc.quality.x&CAM_AUTO)!=0
        ? 0.18*exp2(pc.display.x-cameraState.activeLog)
        : exp2(pc.display.x);
}
layout(binding=15) uniform sampler2D hdrTexture;
layout(binding=16,rgba32f) uniform image2D bloomDownImage;
layout(binding=17,rgba32f) uniform image2D bloomUpImage;
layout(binding=18) uniform sampler2D bloomDownTexture;
layout(binding=19) uniform sampler2D bloomUpTexture;
ivec2 gfBloomExtent(int level) {return max(imageSize(hdrImage)>>(level+1),ivec2(1));}
int gfBloomOffset(int level) {
    int y=0;for(int i=0;i<level;i++)y+=gfBloomExtent(i).y;return y;
}
vec3 gfBloomAtlasTap(sampler2D tex,vec2 p,int level) {
    vec2 extent=vec2(gfBloomExtent(level));
    vec2 pos=clamp(p,vec2(0.5),extent-0.5)+vec2(0,gfBloomOffset(level));
    return max(textureLod(tex,pos/vec2(textureSize(tex,0)),0.0).rgb,vec3(0));
}
vec3 gfBloomTent(sampler2D tex,vec2 p,int level) {
    // Same Grafun tent reconstruction: expand 1:2:1 taps and pair into
    // four hardware bilinear samples at each fractional coordinate.
    vec2 f=fract(p-0.5),base=p-f,left=3.0-2.0*f,right=1.0+2.0*f;
    vec2 lo=base-(1.0-f)/left,hi=base+1.0+f/right,w=right*0.25;
    vec3 a=gfBloomAtlasTap(tex,lo,level);
    vec3 b=gfBloomAtlasTap(tex,vec2(hi.x,lo.y),level);
    vec3 c=gfBloomAtlasTap(tex,vec2(lo.x,hi.y),level);
    vec3 d=gfBloomAtlasTap(tex,hi,level);
    return mix(mix(a,b,w.x),mix(c,d,w.x),w.y);
}
