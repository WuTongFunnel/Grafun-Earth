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
uniform sampler2D sourceTex,detailTex;
uniform bool upsample;
uniform float scatter;
out vec4 result;
vec3 tap(vec2 p){return max(gfLut(sourceTex,p/vec2(textureSize(sourceTex,0))).rgb,vec3(0));}
void main(){
 vec2 p=gl_FragCoord.xy;
 vec3 color;
 if(!upsample){
    vec2 s=p*2.0;color=4.0*tap(s);
    for(int i=-1;i<=1;i+=2){color+=2.0*tap(s+vec2(i*2,0))+2.0*tap(s+vec2(0,i*2));
      for(int j=-1;j<=1;j+=2){vec2 d=vec2(i,j);color+=4.0*tap(s+d)+tap(s+2.0*d);}}
    color/=32.0;
 }else{
    vec2 pos=p*0.5,f=fract(pos-0.5),base=pos-f,left=3.0-2.0*f,right=1.0+2.0*f;
    vec2 lo=base-(1.0-f)/left,hi=base+1.0+f/right,w=right*0.25;
    vec3 a=tap(lo),b=tap(vec2(hi.x,lo.y)),c=tap(vec2(lo.x,hi.y)),d=tap(hi);
    color=mix(texelFetch(detailTex,ivec2(p),0).rgb,mix(mix(a,b,w.x),mix(c,d,w.x),w.y),scatter);
 }
 result=vec4(color,1);
}