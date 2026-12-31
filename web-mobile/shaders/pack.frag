#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D rgbTex,alphaTex;
out vec4 result;
void main(){ivec2 p=ivec2(gl_FragCoord.xy);result=vec4(texelFetch(rgbTex,p,0).rgb,texelFetch(alphaTex,p,0).r);}