#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
struct Frame {vec4 eye; vec4 forward; vec4 right; vec4 up; vec4 sun; ivec4 quality; uvec4 pass; vec4 display;};
uniform Frame pc;
uniform ivec2 uSize;
uniform ivec2 uViewSize;
uniform bool uCull;
uniform bool uFloatLinear;
vec4 gfLut(sampler2D map,vec2 uv){
    if(uFloatLinear)return textureLod(map,uv,0.0);
    ivec2 size=textureSize(map,0);
    vec2 p=clamp(uv*vec2(size)-0.5,vec2(0),vec2(size-1));
    ivec2 lo=ivec2(floor(p)),hi=min(lo+1,size-1);vec2 f=fract(p);
    return mix(mix(texelFetch(map,lo,0),texelFetch(map,ivec2(hi.x,lo.y),0),f.x),
               mix(texelFetch(map,ivec2(lo.x,hi.y),0),texelFetch(map,hi,0),f.x),f.y);
}
uniform sampler2D hdrTexture;
uniform ivec2 meterSize;
out vec4 result;
void main(){
    ivec2 p=min(ivec2(gl_FragCoord.xy/vec2(meterSize)*vec2(uSize)),uSize-1);
    vec4 v=texelFetch(hdrTexture,p,0);
    result=vec4(dot(max(v.rgb,vec3(0)),vec3(0.2126,0.7152,0.0722)),v.a,0,1);
}