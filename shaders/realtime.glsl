// Grafun 26.4.1 atmosphere. Distances are in km. LUT coordinates match the
// pack's baked data, including the square-root height axis for multiple scatter.
vec3 rtSolarTransmission(float mu, float height01)
{
    vec2 uv = vec2(0.5 * mu + 0.5, height01);
    vec4 tau = textureLod(transmittanceLUT, uv, 0.0);
    vec3 ozoneTau = textureLod(ozoneLUT, uv, 0.0).rgb;
    return exp(-tau.rgb - tau.a - ozoneTau);
}

// The projection of a uniform radiance disk onto the local vertical has
// semicircle density. Integrate exact interval areas, so visibility remains
// continuous as a solar limb crosses the planetary horizon.
int rtSunSamples(){return clamp(pc.quality.w,1,128);}
float rtDiskCDF(float x){
    x=clamp(x,-1.0,1.0);
    return 0.5+(asin(x)+x*sqrt(max(0.0,1.0-x*x)))/PI;
}
vec3 rtDiskProjected(float mu,float h,float radius,float angular,int count,bool cosineWeighted){
    float horizon=-sqrt(max(0.0,h*(radius+R)))/radius;
    float cutoff=cosineWeighted?max(horizon,0.0):horizon;
    float y=clamp(h/(ATM-R),0.0,1.0);
    if(count<=0||mu-cutoff>0.055){
        if(mu<cutoff)return vec3(0);
        return rtSolarTransmission(mu,y)*(cosineWeighted?max(mu,0.0):1.0);
    }
    float width=sin(angular)*sqrt(max(0.0,1.0-mu*mu));
    float edge=(cutoff-mu)/max(width,1e-7);
    if(edge>=1.0)return vec3(0);
    float from=max(-1.0,edge),delta=(1.0-from)/float(count);
    vec3 total=vec3(0);
    float cdf=rtDiskCDF(from);
    for(int i=0;i<count;++i){
        float x0=from+float(i)*delta,x1=i==count-1?1.0:from+float(i+1)*delta;
        float next=rtDiskCDF(x1),weight=max(next-cdf,0.0);cdf=next;
        float m=max(cutoff,mu+width*(0.5*(x0+x1)));
        total+=weight*rtSolarTransmission(m,y)*(cosineWeighted?max(m,0.0):1.0);
    }
    return total;
}
vec3 rtBeam(float mu,float h,float radius){
    return rtDiskProjected(mu,h,radius,SUN_ANGLE,diskSun?rtSunSamples():0,false);
}
vec3 rtSunDiffuse(float mu,float h,float radius){
    return rtDiskProjected(mu,h,radius,SUN_ANGLE,diskSun?rtSunSamples():0,true);
}
vec3 rtMoonBeam(float mu,float h,float radius){
    return rtDiskProjected(mu,h,radius,0.00452,diskSun?3:0,false);
}

// Move interval boundaries toward the lowest point of each ray, including
// rays that skim the planet without touching it or start inside the air.
float rtBoundary(float u, float closest)
{
    float x = u - closest;
    return closest + x * abs(x) / max(x < 0.0 ? closest : 1.0 - closest, 1e-7);
}

vec3 rtTransport(vec3 start, vec3 d, float distanceKm, int steps, out vec3 pathT)
{
    pathT=vec3(1.0);
    vec3 radiance=vec3(0.0);
    if (distanceKm <= 0.0) return radiance;
    float closest = clamp(-dot(start, d) / distanceKm, 0.0, 1.0);
    float c = clamp(dot(d, sunDir), -1.0, 1.0);
    float phaseR = (3.0 / (16.0 * PI)) * (1.0 + c * c);
    const float g = 0.76;
    float denom = 1.0 + g * g - 2.0 * g * c;
    float phaseM = (1.0 - g * g) / (4.0 * PI * denom * sqrt(denom));

    float mcos=clamp(dot(d,moonDir),-1.0,1.0);
    float moonPhaseR=(3.0/(16.0*PI))*(1.0+mcos*mcos);
    float md=1.0+g*g-2.0*g*mcos;
    float moonPhaseM=(1.0-g*g)/(4.0*PI*md*sqrt(md));
    float back = distanceKm;
    for (int i = steps - 1; i >= 0; --i)
    {
        float front = distanceKm * rtBoundary(float(i) / float(steps), closest);
        float ds = back - front;
        vec3 p = start + (0.5 * (back + front)) * d;
        back = front;
        float r = length(p);
        float h = max(r - R, 0.0);
        float mu = clamp(dot(p, sunDir) / r, -1.0, 1.0);

        vec3 rayleigh = vec3(0.005802, 0.013558, 0.0331) * exp(-h / 8.0);
        float mie = 0.001998 * exp(-h / 1.2);
        // The ozone table bakes this triangular 10-40 km layer. Use its local
        // profile for view extinction to avoid subtracting two grazing LUT values.
        vec3 ozone = (vec3(0.030056, 0.021862, 0.0021955) / 15.0)
                   * max(0.0, 1.0 - abs(h - 25.0) / 15.0);
        vec3 tau = (rayleigh + mie + ozone) * ds;
        vec3 T = exp(-tau);
        vec3 weight = mix((1.0 - T) / max(tau, vec3(1e-6)),
                          1.0 - 0.5 * tau, lessThan(tau, vec3(0.001)));
        vec2 uv = vec2(0.5 * mu + 0.5, sqrt(h / (ATM - R)));
        vec3 multi = textureLod(multiLUT, uv, 0.0).rgb;
        vec3 direct = rtBeam(mu, h, r);
        vec3 source = rayleigh * (phaseR * direct + multi)
                    + 0.92 * mie * (phaseM * direct + multi);
        if(moonIrradiance>0.0) {
            float mmu=clamp(dot(p,moonDir)/r,-1.0,1.0);
            vec3 ml=rtMoonBeam(mmu,h,r);
            vec3 mMulti=textureLod(multiLUT,vec2(0.5*mmu+0.5,uv.y),0.0).rgb;
            source+=moonIrradiance*(rayleigh*(moonPhaseR*ml+mMulti)+0.92*mie*(moonPhaseM*ml+mMulti));
        }
        radiance = radiance * T + SUN_POWER * source * (ds * weight);
        pathT *= T;
    }
    return radiance;
}

vec3 rtAtmosphere(vec3 start,vec3 d,float distanceKm,int steps,vec3 radiance) {
    vec3 T;vec3 S=rtTransport(start,d,distanceKm,steps,T);return S+T*radiance;
}

// Grafun's folded solar-relative azimuth and quadratic limb mapping.
// The two bands duplicate the geometric horizon to avoid filtering across the
// discontinuity between rays ending on the terrain and rays crossing the limb.
 // The five independent directional bands share an atlas. Its dimensions
 // are runtime-adjustable: use actual sampler dimensions in all mappings.
#define VIEW_W (textureSize(viewScatterLUT,0).x)
#define VIEW_H (textureSize(viewScatterLUT,0).y)
#define VIEW_HALF (VIEW_H/5)
void rtViewBasis(out vec3 zenith,out vec3 tangent,out vec3 side) {
    zenith=normalize(pc.eye.xyz);
    tangent=sunDir-zenith*dot(sunDir,zenith);
    if(dot(tangent,tangent)<1e-10) {
        tangent=vec3(0,0,1)-zenith*zenith.z;
        if(dot(tangent,tangent)<1e-10) tangent=vec3(1,0,0)-zenith*zenith.x;
    }
    tangent=normalize(tangent); side=normalize(cross(zenith,tangent));
}
vec2 rtViewLimits() {
    float r=max(length(pc.eye.xyz),R);
    return vec2(atan(R,sqrt(max(0.0,(r-R)*(r+R)))),
        r<ATM ? PI : atan(ATM,sqrt(max(0.0,(r-ATM)*(r+ATM)))));
}
vec3 rtLUTRay(ivec2 pixel) {
    if(isOrtho())return normalize(pc.forward.xyz);
    vec3 up,fwd,right;rtViewBasis(up,fwd,right);
    vec2 lim=rtViewLimits();
    bool ground=pixel.y<VIEW_HALF;
    float v=float(pixel.y%VIEW_HALF)/float(VIEW_HALF-1);
    float q=1.0-2.0*float(pixel.x)/float(VIEW_W-1);
    vec2 az=vec2(2.0*q,1.0-q*q)/(1.0+q*q);
    float a=ground?mix(lim.x,0.0,v*v):mix(lim.x,lim.y,v*v);
    // Choose the intended side of the tangent at the shared row.
    if(ground) a=min(a,max(0.0,lim.x-1e-6));
    else a=max(a,lim.x+1e-6);
    return normalize(-cos(a)*up+sin(a)*(fwd*az.x+right*az.y));
}
// In an orthographic map, the viewing rays are parallel but their origins
// differ in impact parameter and solar-relative azimuth. Each atlas cell
// represents a distinct parallel ray rather than an angular direction.
vec3 rtLUTOrigin(ivec2 pixel,bool city){
    if(!isOrtho())return pc.eye.xyz;
    vec3 up,fwd,right;rtViewBasis(up,fwd,right);
    bool ground=pixel.y<VIEW_HALF;
    float v=float(pixel.y%VIEW_HALF)/float(VIEW_HALF-1);
    float q=1.0-2.0*float(pixel.x)/float(VIEW_W-1);
    vec2 az=vec2(2.0*q,1.0-q*q)/(1.0+q*q);
    if(city){float phi=(float(pixel.x)/float(VIEW_W-1)-0.5)*2.0*PI;az=vec2(cos(phi),sin(phi));}
    float b=ground?mix(R,0.0,v*v):mix(R,ATM,v*v);
    if(ground)b=min(b,R-0.002);else b=max(b,R+0.002);
    return pc.eye.xyz+b*(fwd*az.x+right*az.y);
}
vec2 rtLUTCoord(vec3 ray,bool ground,vec3 origin) {
    vec3 up,fwd,right;rtViewBasis(up,fwd,right);
    vec2 lim=isOrtho()?vec2(R,ATM):rtViewLimits();
    vec3 key=isOrtho()?origin-pc.eye.xyz:ray;
    vec2 horiz=vec2(dot(key,fwd),dot(key,right));
    float radius=length(horiz);
    float q=radius>1e-8?horiz.x/(radius+abs(horiz.y)):1.0;
    float u=clamp(0.5-0.5*q,0.0,1.0);
    float a=isOrtho()?radius:atan(radius,-dot(ray,up));
    float t=ground?sqrt(clamp((lim.x-a)/max(lim.x,1e-8),0.0,1.0))
        :sqrt(clamp((a-lim.x)/max(lim.y-lim.x,1e-8),0.0,1.0));
    return (vec2(u*float(VIEW_W-1),t*float(VIEW_HALF-1)+(ground?0.0:float(VIEW_HALF)))+0.5)/vec2(VIEW_W,VIEW_H);
}

#include "city_scatter.glsl"

vec3 rtBRDFCos(vec3 n, vec3 v, vec3 l, vec3 albedo, float water)
{
    float nl = max(0.0, dot(n, l));
    float specular = water > 0.0 ? seaBRDF(n, v, l) : 0.0;
    return mix(albedo / PI, vec3(specular), water) * nl;
}

// Source-to-surface transmission is sampled from Grafun optical-depth and ozone LUTs.
// Uniform-disk radial stratification and golden-angle azimuth integrate
// finite-disk glints. A fully visible disk over Lambertian land integrates
// analytically to the same normal irradiance as the collimated source.
vec3 rtSurfaceBeam(vec3 n, vec3 v, vec3 albedo, float water)
{
    float mu = dot(n, sunDir);
    float s = sin(SUN_ANGLE);
    if (mu < -s) return vec3(0.0);
    // Parallel source is one LUT lookup. For fully illuminated Lambertian
    // land well above the horizon, central transmission is sufficient.
    // Near the horizon and on water retain the finite-disk quadrature.
    if(!diskSun)
        return mu<=0.0?vec3(0):SUN_POWER*rtSolarTransmission(mu,0.0)*rtBRDFCos(n,v,sunDir,albedo,water);
    if(water<=0.0)return SUN_POWER*(albedo/PI)*rtSunDiffuse(mu,0.0,R);

    vec3 axis = abs(sunDir.z) < 0.95 ? vec3(0,0,1) : vec3(0,1,0);
    vec3 a = normalize(cross(sunDir, axis));
    vec3 b = cross(sunDir, a);
    vec3 value = vec3(0.0);
    int count=rtSunSamples();
    for(int i=0;i<count;++i)
    {
        float phi=float(i)*2.399963229728653;
        float radius=count==1?0.0:s*sqrt((float(i)+0.5)/float(count));
        float z = sqrt(1.0 - radius * radius);
        vec3 l = z * sunDir + radius * (cos(phi) * a + sin(phi) * b);
        float sampleMu=dot(n,l);
        if(sampleMu<=0.0)continue;
        // Evaluate attenuation along each individual disk direction. This
        // preserves the chromatic extinction of the GGX ocean glint.
        value += rtSolarTransmission(sampleMu,0.0) * rtBRDFCos(n,v,l,albedo,water) / z;
    }
    return SUN_POWER * (value / float(count));
}

vec3 rtSurface(vec3 n, vec3 d, float distanceKm,vec3 origin)
{
    vec4 material = surfaceMap(n,distanceKm);
    vec3 albedo = material.rgb;
    float water = oceanMask(albedo);
    vec3 L = rtSurfaceBeam(n, -d, albedo, water);
    // Alpha is satellite night-light intensity. Warm artificial emission fades
    // in at civil twilight and goes through the same cloud/air transport.
    float night = rtCityNightFactor(n);
    L += material.a * night * max(pc.forward.w,0.0) * CITY_EMISSION;
    float moonMu=dot(n,moonDir);
    if(moonIrradiance>0.0 && moonMu>0.0)
        L += SUN_POWER*moonIrradiance*rtSolarTransmission(moonMu,0.0)*rtBRDFCos(n,-d,moonDir,albedo,water);
    if (water < 1.0)
    {
        // The original sky irradiance grid is tabulated on the endpoints.
        vec2 uv = (vec2(0.5 * dot(n, sunDir) + 0.5, 0.0) * 1023.0 + 0.5) / 1024.0;
        vec3 sky = SUN_POWER * textureLod(irradianceLUT, uv, 0.0).rgb;
        vec2 muv=(vec2(0.5*dot(n,moonDir)+0.5,0.0)*1023.0+0.5)/1024.0;
        sky+=SUN_POWER*moonIrradiance*textureLod(irradianceLUT,muv,0.0).rgb;
        L += (1.0 - water) * albedo * sky / PI;
    }
    if (water > 0.0)
    {
        // Mirror approximation for the sky. The solar disk is already in the
        // GGX integral above and must not be counted a second time.
        vec3 reflected = normalize(reflect(d, n));
        vec3 p = n * R;
        // The lunar disk is also already represented in the direct GGX
        // term; keep its occultation of stars, but do not double its energy.
        float moonCover,moonDistance;gfMoonDisc(p,reflected,moonCover,moonDistance);
        vec3 outside = galaxy(reflected)*(1.0-moonCover) + airglow(p,reflected,1e6);
        vec2 uv=rtLUTCoord(d,true,origin)+vec2(0,2.0*float(VIEW_HALF)/float(VIEW_H));
        vec3 sky=textureLod(viewScatterLUT,uv,0.0).rgb
            + clamp(textureLod(viewTransLUT,uv,0.0).rgb,0.0,1.0)*outside;
        L += water * seaFresnel(-dot(n, d)) * sky;
    }
    return L;
}

#include "cloud_sheet.glsl"
vec3 realtimeRadiance(vec3 ro, vec3 rd)
{
    vec2 air = sphereRoots(ro, rd, ATM);
    if (air.y <= 0.0)
        return gfMoonBackground(ro,rd) + airglow(ro, rd, 1e6);

    float nearT = max(0.0, air.x);
    float lunarCover,lunarT;vec3 lunar=gfMoonDisc(ro,rd,lunarCover,lunarT);
    bool lunarFront=lunarT>=0.0&&lunarT<nearT;
    if(lunarFront&&lunarCover>=0.99999)return lunar;
    float ground = sphereRoots(ro, rd, R).x;
    bool hit = ground >= 0.0;
    float farT = hit ? ground : air.y;
    // Oxygen emission on the camera side of a grazing ray arrives without
    // crossing the dense lower atmosphere. Extinguish the far limb separately.
    float split = clamp(-dot(ro, rd), 0.0, farT);
    vec3 frontGlow = split > 0.0 ? airglow(ro, rd, split) : vec3(0.0);
    vec3 farLight;
    if (hit)
        farLight = rtSurface(normalize(ro + ground * rd), rd, ground,ro);
    else
        farLight = (lunarFront?galaxy(rd)+solarRadiance(rd):lunar+(galaxy(rd)+solarRadiance(rd))*(1.0-lunarCover)) + airglow(ro + rd * split, rd, 1e6);
    if((pc.quality.x&2)==0)farLight=gfCompositeCloudSheet(farLight,ro,rd,farT);
    vec2 coord=rtLUTCoord(rd,hit,ro);
    vec3 scatter=textureLod(viewScatterLUT,coord,0.0).rgb;
    vec3 T=clamp(textureLod(viewTransLUT,coord,0.0).rgb,0.0,1.0);
    // Independent full-azimuth city scatter is already attenuated to camera.
    if((pc.quality.x&1)!=0)
        scatter+=textureLod(viewScatterLUT,rtCityLUTCoord(rd,hit,ro),0.0).rgb*max(pc.forward.w,0.0);
    vec3 scene=frontGlow + scatter + T*farLight;return lunarFront?lunar+scene*(1.0-lunarCover):scene;
}
