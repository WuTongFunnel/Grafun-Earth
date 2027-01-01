// Separate full-azimuth city-light single-scattering LUT. In contrast to the
// sun-relative half-azimuth atmosphere, terrestrial emissivity is asymmetric.
const vec3 CITY_EMISSION=0.00018*vec3(1.0,0.70,0.36);
int rtCityDirections(){return clamp(pc.quality.y,4,128);}
float rtCityNightFactor(vec3 n){
    return 1.0-smoothstep(-0.104528,-0.008727,dot(n,sunDir));
}
vec3 rtCityOpticalDepth(float mu,float h){
    vec2 uv=clamp(vec2(0.5*mu+0.5,h/(ATM-R)),0.0,1.0);
    vec4 tau=textureLod(transmittanceLUT,uv,0.0);
    return tau.rgb+tau.a+textureLod(ozoneLUT,uv,0.0).rgb;
}
// Sample the same visible ground cone for both atmosphere and cloud illumination.
// The fully-night cloud cache applies local twilight at display time.
vec3 rtCityCloudIrradiance(vec3 n,float h,int count){
    float r=R+h,capCos=sqrt(h*(r+R))/r,omega=2.0*PI*(1.0-capCos);
    vec3 a=normalize(cross(abs(n.y)<0.90?vec3(0,1,0):vec3(1,0,0),n)),b=cross(n,a);
    vec3 sum=vec3(0);
    for(int i=0;i<count;i++){
        float cosine=mix(1.0,capCos,(float(i)+0.5)/float(count));
        float si=sqrt(max(0.0,1.0-cosine*cosine)),phi=float(i)*2.399963229728653;
        vec3 wi=normalize(-cosine*n+si*(cos(phi)*a+sin(phi)*b));
        float d=r*cosine,disc=max(0.0,d*d-h*(r+R));
        float t=h*(r+R)/max(d+sqrt(disc),1e-6);
        vec3 groundN=normalize(n*r+t*wi);
        float muG=max(dot(groundN,-wi),0.0);
        float arc=t*sqrt(omega/float(count))/sqrt(max(muG,0.025));
        float texelAngle=2.0*PI*R/float(textureSize(earthMap,0).x);
        float lod=max(0.0,log2(max(arc/texelAngle,1e-6)));
        vec2 uv=vec2(0.25-longitude(groundN)/(2.0*PI),0.5+asin(clamp(groundN.y,-1.0,1.0))/PI);
        float emission=textureLod(earthMap,uv,lod).a;
        if(emission<=0.0)continue;
        vec3 tauG=rtCityOpticalDepth(muG,0.0),tauP=rtCityOpticalDepth(cosine,h);
        sum+=CITY_EMISSION*emission*exp(-max(tauG-tauP,vec3(0)))*cosine;
    }
    return sum*(omega/float(count));
}
vec3 rtCitySource(vec3 p,vec3 viewDir,vec3 betaR,float betaM){
    float r=max(length(p),R+0.001),h=r-R;
    vec3 n=normalize(p);p=n*r;
    float capCos=sqrt(max(0.0,(r-R)*(r+R)))/r;
    // If the entire externally visible ground cap is in daylight, there are
    // no city emitters to integrate. No RGB albedo sampling in this path.
    if(dot(n,sunDir)>capCos)return vec3(0.0);
    float omega=2.0*PI*(1.0-capCos);
    vec3 a=normalize(cross(abs(n.y)<0.90?vec3(0,1,0):vec3(1,0,0),n));
    vec3 b=cross(n,a);
    const float g=0.76;
    vec3 sum=vec3(0.0);
    int count=rtCityDirections();
    for(int i=0;i<count;i++){
        float u=(float(i)+0.5)/float(count);
        float cosine=mix(1.0,capCos,u);
        float si=sqrt(max(0.0,1.0-cosine*cosine));
        float phi=float(i)*2.399963229728653;
        // Incoming direction from scattering point toward ground.
        vec3 wi=normalize(-cosine*n+si*(cos(phi)*a+sin(phi)*b));
        float d=r*cosine;
        float disc=max(0.0,d*d-h*(r+R));
        float t=h*(r+R)/max(d+sqrt(disc),1e-6);
        vec3 groundN=normalize(p+t*wi);
        float night=rtCityNightFactor(groundN);
        if(night<=0.0)continue;
        float muG=max(dot(groundN,-wi),0.0);
        // Use a mip level representing this solid-angle sample's ground
        // footprint. Only the night-light alpha is fetched, never RGB.
        float arc=t*sqrt(omega/float(count))/sqrt(max(muG,0.025));
        float texelAngle=2.0*PI*R/float(textureSize(earthMap,0).x);
        float lod=max(0.0,log2(max(arc/texelAngle,1e-6)));
        vec2 uv=vec2(0.25-longitude(groundN)/(2.0*PI),0.5+asin(clamp(groundN.y,-1.0,1.0))/PI);
        float emission=textureLod(earthMap,uv,lod).a*night;
        if(emission<=0.0)continue;
        // Segment optical depth via endpoint subtraction along the same
        // outgoing ray: ground->TOA minus scatter point->TOA.
        vec3 tauG=rtCityOpticalDepth(muG,0.0);
        vec3 tauP=rtCityOpticalDepth(cosine,h);
        vec3 incomingT=exp(-max(tauG-tauP,vec3(0.0)));
        float c=clamp(dot(viewDir,wi),-1.0,1.0);
        float pr=3.0/(16.0*PI)*(1.0+c*c);
        float k=1.0+g*g-2.0*g*c;
        float pm=(1.0-g*g)/(4.0*PI*k*sqrt(k));
        vec3 scattering=incomingT*(betaR*pr+0.92*betaM*pm);
        if((pc.quality.x&4)!=0){
            // Approximate this terrestrial emitter by a reversed parallel
            // beam from the sky, using the existing unit solar multi LUT.
            // wi points into the ground; -wi is the virtual sky source.
            float mu=clamp(dot(n,-wi),0.0,1.0);
            vec2 multiUV=vec2(0.5*mu+0.5,sqrt(clamp(h/(ATM-R),0.0,1.0)));
            vec3 multi=max(textureLod(multiLUT,multiUV,0.0).rgb,vec3(0.0));
            // The LUT already includes virtual sky-to-medium attenuation;
            // retain the real ground-to-point attenuation only for direct.
            scattering+=(betaR+0.92*betaM)*multi;
        }
        sum+=CITY_EMISSION*emission*scattering;
    }
    return sum*(omega/float(count));
}
vec3 rtCityTransport(vec3 start,vec3 d,float distanceKm,int steps){
    if(distanceKm<=0.0)return vec3(0);
    float closest=clamp(-dot(start,d)/distanceKm,0.0,1.0);
    vec3 S=vec3(0.0),T=vec3(1.0);
    float front=0.0;
    for(int i=1;i<=steps;++i){
        float back=distanceKm*rtBoundary(float(i)/float(steps),closest);
        float ds=back-front;
        vec3 p=start+0.5*(front+back)*d;front=back;
        float h=max(length(p)-R,0.0);
        vec3 betaR=vec3(0.005802,0.013558,0.0331)*exp(-h/8.0);
        float betaM=0.001998*exp(-h/1.2);
        vec3 ozone=(vec3(0.030056,0.021862,0.0021955)/15.0)*max(0.0,1.0-abs(h-25.0)/15.0);
        vec3 tau=(betaR+betaM+ozone)*ds,tr=exp(-tau);
        vec3 w=mix((1.0-tr)/max(tau,vec3(1e-6)),1.0-0.5*tau,lessThan(tau,vec3(0.001)));
        vec3 source=rtCitySource(p,d,betaR,betaM);
        S+=T*source*(ds*w);
        T*=tr;
        if(max(T.r,max(T.g,T.b))<1e-6)break;
    }
    return S;
}
vec3 rtCityLUTRay(ivec2 pixel){
    if(isOrtho())return normalize(pc.forward.xyz);
    vec3 up,fwd,right;rtViewBasis(up,fwd,right);
    vec2 lim=rtViewLimits();
    bool ground=pixel.y<VIEW_HALF;
    float v=float(pixel.y%VIEW_HALF)/float(VIEW_HALF-1);
    float phi=(float(pixel.x)/float(VIEW_W-1)-0.5)*2.0*PI;
    float a=ground?mix(lim.x,0.0,v*v):mix(lim.x,lim.y,v*v);
    if(ground)a=min(a,max(0.0,lim.x-1e-6));else a=max(a,lim.x+1e-6);
    return normalize(-cos(a)*up+sin(a)*(cos(phi)*fwd+sin(phi)*right));
}
vec2 rtCityLUTCoord(vec3 ray,bool ground,vec3 origin){
    vec3 up,fwd,right;rtViewBasis(up,fwd,right);
    vec3 key=isOrtho()?origin-pc.eye.xyz:ray;
    vec2 h=vec2(dot(key,fwd),dot(key,right));
    float u=0.5+atan(h.y,h.x)/(2.0*PI);
    vec2 base=rtLUTCoord(ray,ground,origin);
    return vec2((clamp(u,0.0,1.0)*float(VIEW_W-1)+0.5)/float(VIEW_W),
        base.y+3.0*float(VIEW_HALF)/float(VIEW_H));
}