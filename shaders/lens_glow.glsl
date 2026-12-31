// Original Grafun post-TAA sun and moon lens shape adapted to the native
// camera basis. Source transfer is computed once per frame, not per pixel.
vec3 gfLensRay(vec2 offset) {
    float aspect=float(imageSize(hdrImage).x)/float(imageSize(hdrImage).y);
    return normalize(pc.forward.xyz+2.0*pc.eye.w*(offset.x*aspect*pc.right.xyz-offset.y*pc.up.xyz));
}
float gfLensPhase(float mu) {
    const float g=0.75;float b=1+g*g-2*g*clamp(mu,-1.0,1.0);
    return (1-g*g)/(4.0*CAM_PI*b*sqrt(b));
}
vec2 gfLensUV(vec3 d){
    float z=max(1e-6,dot(d,pc.forward.xyz));float a=float(imageSize(hdrImage).x)/float(imageSize(hdrImage).y);
    return 0.5+0.5*vec2(dot(d,pc.right.xyz)/(z*pc.eye.w*a),-dot(d,pc.up.xyz)/(z*pc.eye.w));
}
float gfLensSpikes(vec2 uv,vec3 dir) {
    if(dot(pc.forward.xyz,dir)<0.0)return 0.0;
    vec2 delta=uv-gfLensUV(dir);vec2 axis=delta*inversesqrt(max(dot(delta,delta),1e-12));
    // Grafun's OpenGL UV has +Y upwards. Its normalize(vec2(1.0))
    // is a diagonal, not a horizontal axis; Vulkan image UV flips Y.
    float vertical=pow(abs(axis.y),250.0);
    float diagonal=pow(abs(dot(axis,vec2(0.7071067811865476,-0.7071067811865476))),250.0);
    return 0.075*0.25*(vertical+diagonal);
}
vec3 gfCameraHalo(vec2 uv) {
    if((pc.quality.x&CAM_HALO)==0)return vec3(0);
    vec3 result=vec3(0),ray=gfLensRay(uv-0.5),sun=pc.sun.xyz;
    if(any(greaterThan(cameraState.sunLens.rgb,vec3(0)))){
        vec2 off=uv-0.5;vec3 scales=vec3(0.11,0.10,0.09),disc;
        float radius=2.0*sin(radians(0.25)*0.5);
        float pixel=2.0*pc.eye.w/float(imageSize(hdrImage).y);
        for(int i=0;i<3;i++){
            float distance=length(gfLensRay(-off*scales[i])-sun);
            float aa=max(pixel*scales[i]*0.5,1e-7);
            disc[i]=1.0-smoothstep(radius-aa,radius+aa,distance);
        }
        vec3 ghost=disc*(length(off)*0.1);
        result+=(ghost+0.25*gfLensPhase(dot(ray,sun))*(0.075+gfLensSpikes(uv,sun)))*cameraState.sunLens.rgb;
    }
    if(any(greaterThan(cameraState.moonLens.rgb,vec3(0)))){
        vec3 moon=uintBitsToFloat(pc.pass.xyz);
        result+=cameraState.moonLens.rgb*0.25*gfLensPhase(dot(ray,moon))*(0.075+gfLensSpikes(uv,moon));
    }
    return result*max(pc.forward.w,0.0);
}
