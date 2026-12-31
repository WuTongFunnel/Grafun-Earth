#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
struct Frame {vec4 eye; vec4 forward; vec4 right; vec4 up; vec4 sun; ivec4 quality; uvec4 pass; vec4 display;};
uniform Frame pc;
uniform ivec2 uSize;
uniform ivec2 uViewSize;
uniform bool uCull;
uniform int uCitySteps;
uniform bool uFloatLinear;
vec4 gfLut(sampler2D map,vec2 uv){
    if(uFloatLinear)return textureLod(map,uv,0.0);
    ivec2 size=textureSize(map,0);
    vec2 p=clamp(uv*vec2(size)-0.5,vec2(0),vec2(size-1));
    ivec2 lo=ivec2(floor(p)),hi=min(lo+1,size-1);vec2 f=fract(p);
    return mix(mix(texelFetch(map,lo,0),texelFetch(map,ivec2(hi.x,lo.y),0),f.x),
               mix(texelFetch(map,ivec2(lo.x,hi.y),0),texelFetch(map,hi,0),f.x),f.y);
}
#define REALTIME

uniform sampler2D earthMap;
#ifdef REALTIME
uniform sampler2D transmittanceLUT;
uniform sampler2D ozoneLUT;
uniform sampler2D multiLUT;
uniform sampler2D irradianceLUT;
uniform sampler2D viewScatterLUT;
uniform sampler2D viewTransLUT;
uniform sampler2D cloudMap;

#endif

const float PI=3.141592653589793, R=6371.0, ATM=6471.0, SUN_ANGLE=0.00465;
const vec3 SUN_POWER=vec3(PI);
#define sunDir (pc.sun.xyz)
#define roughness (pc.sun.w)
#define maxDepth (pc.quality.x)
#define sphereSamples (abs(pc.quality.y))
#define rtSteps (pc.quality.z)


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
    return 2.0*tanFov/float(uSize.y);
}
float pixelFootprint(float distanceKm){
    return isOrtho()?(-2.0*pc.eye.w/float(uSize.y)):pixelAngle()*distanceKm;
}
float longitude(vec3 n) {
    return dot(n.xz,n.xz) < 1e-14 ? 0.0 : atan(n.x,n.z);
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
vec3 airglow(vec3 ro,vec3 rd,float tMax) {
    if(pc.up.w<=0.0 || tMax<=0.0) return vec3(0);
    float green=shellIntegral(ro,rd,tMax,96.0,8.0);
    float red=shellIntegral(ro,rd,tMax,250.0,52.5);
    // Original Grafun CIE calibration, rescaled from sunk to SUN_POWER=PI.
    const float Em557=0.889039109854*(48.35e-6*PI/127500.0)/0.879708068871;
    const float Em630=0.972681096997*(2.72e-6*PI/127500.0)/0.247217951190;
    const mat3 xyzToRGB=mat3(3.2406,-0.9689,0.0557,-1.5372,1.8758,-0.2040,-0.4986,0.0415,1.0570);
    vec3 XYZ=Em557*green*vec3(0.5566,0.9973,0.0047)+Em630*red*vec3(0.6424,0.2650,0.0);
    return pc.up.w*max(xyzToRGB*XYZ,vec3(0.0));
}
// All BRDF directions point away from the interface. roughness is GGX alpha.
float seaFresnel(float cosVH)
{
    float x = 1.0 - clamp(cosVH, 0.0, 1.0);
    float xx = x * x;
    return 0.0204 + 0.9796 * xx * xx * x;
}

float seaG1(float cosTheta)
{
    float c = clamp(cosTheta, 0.0, 1.0);
    float a = max(roughness, 0.001);
    return 2.0 * c / (c + sqrt(a * a * (1.0 - c * c) + c * c));
}

float seaBRDF(vec3 n, vec3 v, vec3 l)
{
    float nv = dot(n, v);
    float nl = dot(n, l);
    if (nv <= 0.0 || nl <= 0.0) return 0.0;
    vec3 h = normalize(v + l);
    float nh = clamp(dot(n, h), 0.0, 1.0);
    float a = max(roughness, 0.001);
    float d = (1.0 - nh) * (1.0 + nh) + (a * nh) * (a * nh);
    float D = (a * a) / (PI * d * d);
    return D * seaFresnel(dot(v, h)) * seaG1(nv) * seaG1(nl) / (4.0 * nv * nl);
}

// The visible disk has the same integrated, normal-incidence irradiance as
// the directional source. Only primary rays evaluate this with explicit NEE.
vec3 solarRadiance(vec3 rd)
{
    float s = sin(SUN_ANGLE);
    return dot(rd, sunDir) >= cos(SUN_ANGLE) ? SUN_POWER / (PI * s * s) : vec3(0.0);
}

#ifdef REALTIME



#endif
vec3 cameraOrigin(ivec2 coord,vec2 offset){
    if(!isOrtho())return pc.eye.xyz;
    vec2 size=vec2(uSize);
    vec2 plane=(2.0*(vec2(coord)+offset)-size)*(-pc.eye.w)/size.y;
    return pc.eye.xyz+plane.x*pc.right.xyz-plane.y*pc.up.xyz;
}
vec3 cameraRay(ivec2 coord,vec2 offset) {
    if(isOrtho())return normalize(pc.forward.xyz);
    vec2 size=vec2(uSize);
    vec2 plane=(2.0*(vec2(coord)+offset)-size)*pc.eye.w/size.y;
    return normalize(pc.forward.xyz+plane.x*pc.right.xyz-plane.y*pc.up.xyz);
}


// Grafun 26.4.1 atmosphere. Distances are in km. LUT coordinates match the
// pack's baked data, including the square-root height axis for multiple scatter.
vec3 rtSolarTransmission(float mu, float height01)
{
    vec2 uv = vec2(0.5 * mu + 0.5, height01);
    vec4 tau = gfLut(transmittanceLUT,uv);
    vec3 ozoneTau = gfLut(ozoneLUT,uv).rgb;
    return exp(-tau.rgb - tau.a - ozoneTau);
}

// Parallel solar source: one transmission lookup, with the geometric horizon.
vec3 rtBeam(float mu,float h,float radius){
    float horizon=-sqrt(max(0.0,h*(radius+R)))/radius;
    return mu<horizon?vec3(0.0):rtSolarTransmission(mu,clamp(h/(ATM-R),0.0,1.0));
}
vec3 rtSunDiffuse(float mu,float h,float radius){
    return mu<=0.0?vec3(0.0):rtSolarTransmission(mu,clamp(h/(ATM-R),0.0,1.0))*mu;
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
        vec3 multi = gfLut(multiLUT,uv).rgb;
        vec3 direct = rtBeam(mu, h, r);
        vec3 source = rayleigh * (phaseR * direct + multi)
                    + 0.92 * mie * (phaseM * direct + multi);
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
#define VIEW_W (uViewSize.x)
#define VIEW_H (uViewSize.y)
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

// Separate full-azimuth city-light single-scattering LUT. In contrast to the
// sun-relative half-azimuth atmosphere, terrestrial emissivity is asymmetric.
const vec3 CITY_EMISSION=0.00018*vec3(1.0,0.70,0.36);
int rtCityDirections(){return clamp(pc.quality.y,4,128);}
float rtCityNightFactor(vec3 n){
    return 1.0-smoothstep(-0.104528,-0.008727,dot(n,sunDir));
}
vec3 rtCityOpticalDepth(float mu,float h){
    vec2 uv=clamp(vec2(0.5*mu+0.5,h/(ATM-R)),0.0,1.0);
    vec4 tau=gfLut(transmittanceLUT,uv);
    return tau.rgb+tau.a+gfLut(ozoneLUT,uv).rgb;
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
        sum+=CITY_EMISSION*emission*incomingT*(betaR*pr+0.92*betaM*pm);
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
vec3 rtSurfaceBeam(vec3 n,vec3 v,vec3 albedo,float water){
    float mu=dot(n,sunDir);
    return mu<=0.0?vec3(0.0):SUN_POWER*rtSolarTransmission(mu,0.0)*rtBRDFCos(n,v,sunDir,albedo,water);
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
    if (water < 1.0)
    {
        // The original sky irradiance grid is tabulated on the endpoints.
        vec2 uv = (vec2(0.5 * dot(n, sunDir) + 0.5, 0.0) * 1023.0 + 0.5) / 1024.0;
        vec3 sky = SUN_POWER * gfLut(irradianceLUT,uv).rgb;

        L += (1.0 - water) * albedo * sky / PI;
    }
    if (water > 0.0)
    {
        // Mirror approximation for the sky. The solar disk is already in the
        // GGX direct term above and must not be counted a second time.
        vec3 reflected = normalize(reflect(d, n));
        vec3 p = n * R;
        vec3 outside = airglow(p,reflected,1e6);
        vec2 uv=rtLUTCoord(d,true,origin)+vec2(0,2.0*float(VIEW_HALF)/float(VIEW_H));
        vec3 sky=gfLut(viewScatterLUT,uv).rgb
            + clamp(gfLut(viewTransLUT,uv).rgb,0.0,1.0)*outside;
        L += water * seaFresnel(-dot(n, d)) * sky;
    }
    return L;
}

// NASA Blue Marble (2002) cloud mosaic, a true satellite-derived 2D texture.
// North at top, -180 to +180 degrees east, independent straight RGB and coverage.
const float GF_CLOUD_SHEET_HEIGHT_KM=7.0;
const float GF_CLOUD_SHEET_OPACITY=0.85;
vec4 gfCloudSheetRGBA(vec3 normal,vec3 rd,float distanceKm) {
    vec2 uv=vec2(0.5+longitude(normal)/(2.0*PI),0.5-asin(clamp(normal.y,-1.0,1.0))/PI);
    float footprint=float(textureSize(cloudMap,0).x)*pixelFootprint(distanceKm)
        /(2.0*PI*(R+GF_CLOUD_SHEET_HEIGHT_KM)*max(abs(dot(normal,rd)),0.12));
    float lod=max(0.0,log2(max(footprint,0.01)));
    float alpha=textureLod(cloudMap,uv,lod).r*GF_CLOUD_SHEET_OPACITY;
    float light=max(dot(normal,sunDir),0.0);
    vec2 irradianceUV=(vec2(0.5*dot(normal,sunDir)+0.5,0.0)*1023.0+0.5)/1024.0;
    vec3 ambient=gfLut(irradianceLUT,irradianceUV).rgb*0.85;
    const float h=GF_CLOUD_SHEET_HEIGHT_KM/(ATM-R);
    vec3 direct=rtSunDiffuse(dot(normal,sunDir),GF_CLOUD_SHEET_HEIGHT_KM,R+GF_CLOUD_SHEET_HEIGHT_KM);
    vec3 rgb=vec3(0.88)*(direct+ambient);
    return vec4(rgb,alpha);
}
vec3 gfCompositeCloudSheet(vec3 background,vec3 ro,vec3 rd,float maxDistance) {
    vec2 roots=sphereRoots(ro,rd,R+GF_CLOUD_SHEET_HEIGHT_KM);
    for(int i=1;i>=0;--i) {
        float t=roots[i];
        if(t<=0.0||t>=maxDistance)continue;
        if(i==0 && abs(roots.y-roots.x)<0.001)continue;
        vec4 cloud=gfCloudSheetRGBA(normalize(ro+rd*t),rd,t);
        background=mix(background,cloud.rgb,cloud.a);
    }
    return background;
}

vec3 realtimeRadiance(vec3 ro, vec3 rd)
{
    vec2 air = sphereRoots(ro, rd, ATM);
    if (air.y <= 0.0)
        return solarRadiance(rd) + airglow(ro, rd, 1e6);

    float nearT = max(0.0, air.x);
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
        farLight = solarRadiance(rd) + airglow(ro + rd * split, rd, 1e6);
    if((pc.quality.x&2)==0)farLight=gfCompositeCloudSheet(farLight,ro,rd,farT);
    vec2 coord=rtLUTCoord(rd,hit,ro);
    vec3 scatter=gfLut(viewScatterLUT,coord).rgb;
    vec3 T=clamp(gfLut(viewTransLUT,coord).rgb,0.0,1.0);
    // Independent full-azimuth city scatter is already attenuated to camera.
    if((pc.quality.x&1)!=0)
        scatter+=gfLut(viewScatterLUT,rtCityLUTCoord(rd,hit,ro)).rgb*max(pc.forward.w,0.0);
    return frontGlow + scatter + T*farLight;
}

layout(location=0) out vec4 outScatter;
layout(location=1) out vec4 outTrans;
// Each atlas texel must be valid over its bilinear reconstruction support,
// not only at its own ray. Bound the angular variation by one full texel
// in each axis of the nonlinear parameterization. Both halves of the
// sun-relative folded azimuth map can sample the same texel.
bool gfFrustumMaySample(vec3 ray,float angularMargin){
    float h=pc.eye.w*float(uSize.x)/float(uSize.y);
    float v=pc.eye.w;
    float delta=2.0*sin(0.5*min(angularMargin,PI));
    float z=dot(ray,pc.forward.xyz);
    if(z < -delta)return false;
    if(abs(dot(ray,pc.right.xyz))-h*z > delta*sqrt(1.0+h*h))return false;
    if(abs(dot(ray,pc.up.xyz))-v*z > delta*sqrt(1.0+v*v))return false;
    return true;
}
bool gfSkyTexelRequired(ivec2 p,vec3 ro,vec3 rd,bool city,bool ground){
    if(!uCull)return true; // full LUT A/B mode
    if(isOrtho()){
        vec3 offset=ro-pc.eye.xyz;
        float range=ground?R:ATM-R;
        float margin=2.0*range/float(VIEW_HALF-1)+ATM*(city?2.0*PI:4.0)/float(VIEW_W-1)+0.01;
        float hh=-pc.eye.w,hw=hh*float(uSize.x)/float(uSize.y);
        if(abs(dot(offset,pc.right.xyz))<=hw+margin&&abs(dot(offset,pc.up.xyz))<=hh+margin)return true;
        if(!city){vec3 up,tangent,side;rtViewBasis(up,tangent,side);offset-=2.0*dot(offset,side)*side;
            return abs(dot(offset,pc.right.xyz))<=hw+margin&&abs(dot(offset,pc.up.xyz))<=hh+margin;}
        return false;
    }
    vec2 lim=rtViewLimits();
    float range=ground?lim.x:lim.y-lim.x;
    float margin=2.0*range/float(VIEW_HALF-1)+(city?2.0*PI:4.0)/float(VIEW_W-1)+0.001;
    if(gfFrustumMaySample(rd,margin))return true;
    if(!city){
        vec3 up,tangent,side;rtViewBasis(up,tangent,side);
        return gfFrustumMaySample(rd-2.0*dot(rd,side)*side,margin);
    }
    return false;
}
void main() {
    ivec2 p=ivec2(gl_FragCoord.xy);
    if(any(greaterThanEqual(p,uViewSize)))return;
    float epoch=abs(pc.forward.w);
    // Two added bands store the asymmetric city atmosphere. No work is
    // dispatched to these bands when the player disables city scattering.
    if(p.y>=3*VIEW_HALF){
        if((pc.quality.x&1)==0)discard;
        ivec2 local=p-ivec2(0,3*VIEW_HALF);
        vec3 ro=rtLUTOrigin(local,true),rd=rtCityLUTRay(local);
        if(!gfSkyTexelRequired(p,ro,rd,true,local.y<VIEW_HALF))discard;
        vec2 air=sphereRoots(ro,rd,ATM);
        float start=max(air.x,0.0),stop=air.y;
        if(local.y<VIEW_HALF){
            float ground=sphereRoots(ro,rd,R).x;
            if(ground<0.0)ground=max(-dot(ro,rd),0.0);
            stop=min(stop,ground);
        }
        vec3 S=vec3(0.0);
        if(stop>start)S=rtCityTransport(ro+rd*start,rd,stop-start,uCitySteps);
        outScatter=vec4(S,epoch);
        outTrans=vec4(1.0);
        return;
    }
    bool ocean=p.y>=2*VIEW_HALF;
    ivec2 mapped=ocean?p-ivec2(0,2*VIEW_HALF):p;
    vec3 ro=rtLUTOrigin(mapped,false), rd=rtLUTRay(mapped);
    if(!gfSkyTexelRequired(p,ro,rd,false,mapped.y<VIEW_HALF))discard;
    if(ocean) {
        float ground=sphereRoots(ro,rd,R).x;
        if(ground<0.0)ground=max(-dot(ro,rd),0.0);
        vec3 n=normalize(ro+ground*rd);
        vec3 reflected=normalize(reflect(rd,n));
        vec3 origin=n*(R+0.001);
        float t=max(0.0,sphereRoots(origin,reflected,ATM).y);
        vec3 T;vec3 S=rtTransport(origin,reflected,t,rtSteps,T);
        outScatter=vec4(S,epoch);
        outTrans=vec4(T,1);
        return;
    }
    vec2 air=sphereRoots(ro,rd,ATM);
    float start=max(air.x,0.0), stop=air.y;
    if(p.y<VIEW_HALF) {
        float ground=sphereRoots(ro,rd,R).x;
        if(ground<0.0)ground=max(-dot(ro,rd),0.0);
        stop=min(stop,ground);
    }
    vec3 T=vec3(1.0), S=vec3(0.0);
    if(stop>start)S=rtTransport(ro+start*rd,rd,stop-start,rtSteps,T);
    outScatter=vec4(S,epoch);
    outTrans=vec4(T,1);
}
