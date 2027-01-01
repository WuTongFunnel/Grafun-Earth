// Volume path tracing, distances in km. No transmittance or scattering LUTs.
// Each branch carries RGB throughput, including inverse sampling densities.
struct PTPath {
    vec3 o, d, weight;
};
struct PTScatter {
    vec3 p, rayleigh, mie;
};

const float ptG = 0.76;
const vec3 ptBetaR = vec3(0.005802, 0.013558, 0.033100);
const vec3 ptBetaO3 = vec3(0.030056, 0.021862, 0.0021955) / 15.0;

float ptMass(vec3 w) { return w.x + w.y + w.z; }

mat3 ptFrame(vec3 z)
{
    vec3 axis = abs(z.z) < 0.95 ? vec3(0, 0, 1) : vec3(0, 1, 0);
    vec3 x = normalize(cross(axis, z));
    return mat3(x, cross(z, x), z);
}

vec3 ptExtinction(vec3 p, out vec3 rayleigh, out float mie)
{
    float h = max(0.0, length(p) - R);
    rayleigh = ptBetaR * exp(-h / 8.0);
    mie = 0.001998 * exp(-h / 1.2);
    float ozone = max(0.0, 1.0 - abs(h - 25.0) / 15.0);
    return rayleigh + mie + ptBetaO3 * ozone;
}

// Each side of a grazing ray has its own quadratic grid, densest at the
// lowest altitude. Two Gauss nodes per interval for direct solar shadows.
vec3 ptOpticalDepth(vec3 low, vec3 d, float len)
{
    vec3 tau = vec3(0.0);
    vec3 r;
    float m;
    int N = clamp(rtSteps / 2, 4, 64);
    for (int i = 0; i < N; ++i) {
        float t0 = len * float(i * i) / float(N * N);
        float dt = len * float(2 * i + 1) / float(N * N);
        vec3 a = low + (t0 + 0.2113248654 * dt) * d;
        vec3 b = low + (t0 + 0.7886751346 * dt) * d;
        tau += ptExtinction(a, r, m) * (0.5 * dt);
        tau += ptExtinction(b, r, m) * (0.5 * dt);
    }
    return tau;
}

float ptCloudOpacity(vec3 n,float dist) {
    if(pc.quality.y<0)return 0.0;
    vec2 uv=gfCloudUV(n);
    float footprint=float(textureSize(cloudMap,0).x)*pixelFootprint(dist)/(2.0*PI*(R+7.0));
    return clamp(0.85*textureLod(cloudMap,uv,max(0.0,log2(max(footprint,0.01)))).r,0.0,1.0);
}
float ptCloudTrans(vec3 p,vec3 l) {
    if(pc.quality.y<0)return 1.0;
    vec2 roots=sphereRoots(p,l,R+7.0);
    float t=1.0;
    for(int i=0;i<2;i++) if(roots[i]>0.004 && (i==0 || roots.y-roots.x>0.004))
        t*=1.0-ptCloudOpacity(normalize(p+l*roots[i]),roots[i]);
    return t;
}
vec3 ptSunTransmittance(vec3 p, vec3 l)
{
    float along = dot(p, l);
    float radius = length(p);
    if (along < -sqrt(max(0.0, (radius - R) * (radius + R)))) return vec3(0.0);
    float endT = sphereRoots(p, l, ATM).y;
    if (endT <= 0.0) return vec3(1.0);
    float closest = clamp(-along, 0.0, endT);
    vec3 low = p + l * closest;
    vec3 tau = ptOpticalDepth(low, l, endT - closest);
    if (closest > 0.0) tau += ptOpticalDepth(low, -l, closest);
    return exp(-tau)*ptCloudTrans(p,l);
}

// Integrate L_sun dOmega using a uniform spherical cap. A matched disk
// has L_sun = E / (pi sin²(alpha)), giving L_sun/pdf = E / cos²(alpha/2).
vec3 ptSun(inout uint rng, out vec3 l)
{
    l = sunDir;
    if (!diskSun) return SUN_POWER;
    float s = sin(0.5 * SUN_ANGLE);
    float u = random01(rng) * s * s;
    float phi = 2.0 * PI * random01(rng);
    float st = 2.0 * sqrt(u * (1.0 - u));
    l = normalize(ptFrame(sunDir) * vec3(st * cos(phi), st * sin(phi), 1.0 - 2.0 * u));
    return SUN_POWER / (1.0 - s * s);
}

vec2 ptPhase(float mu)
{
    mu = clamp(mu, -1.0, 1.0);
    float b = 1.0 + ptG * ptG - 2.0 * ptG * mu;
    return vec2(3.0 * (1.0 + mu * mu) / (16.0 * PI),
                (1.0 - ptG * ptG) / (4.0 * PI * b * sqrt(b)));
}

// One MC sample of the complete spherical scattering integral at this
// volume vertex. Invert the exact Rayleigh and Henyey-Greenstein CDFs.
// Both components have support over the entire 4 pi solid angle.
PTPath ptSphere(PTScatter e, vec3 forward, int stratum, int count, inout uint rng)
{
    float pm = ptMass(e.mie) / ptMass(e.rayleigh + e.mie);
    float xi = (float(stratum) + random01(rng)) / float(count);
    float mu;
    if (xi < pm) {
        float u = xi / pm;
        float q = (1.0 - ptG * ptG) / (1.0 + ptG * (2.0 * u - 1.0));
        mu = (1.0 + ptG * ptG - q * q) / (2.0 * ptG);
    } else {
        float u = (xi - pm) / max(1.0 - pm, 1e-8);
        mu = 2.0 * sinh(asinh(4.0 * u - 2.0) / 3.0);
    }
    mu = clamp(mu, -1.0, 1.0);
    float phi = 2.0 * PI * random01(rng);
    float st = sqrt(max(0.0, 1.0 - mu * mu));
    vec3 d = normalize(ptFrame(forward) * vec3(st * cos(phi), st * sin(phi), mu));
    vec2 phase = ptPhase(mu);
    float pdf = mix(phase.x, phase.y, pm);
    vec3 w = (e.rayleigh * phase.x + e.mie * phase.y) / (pdf * float(count));
    return PTPath(e.p, d, w);
}

// Forced scattering. Integrate zero-collision transport separately and
// draw a collision from the beam's scattering distribution. The reservoir
// avoids a second pass over the optical-depth quadrature intervals.
PTScatter ptMedium(PTPath ray, float startT, float endT, int steps,
                   bool scatter, inout uint rng, out vec3 transmitted)
{
    transmitted = ray.weight;
    PTScatter e = PTScatter(ray.o, vec3(0), vec3(0));
    float total = 0.0;
    if (endT <= startT) return e;
    float lowT = clamp(-dot(ray.o, ray.d), startT, endT);
    vec3 low = ray.o + lowT * ray.d;
    for (int side = 0; side < 2; ++side) {
        bool descending = side == 0;
        float len = descending ? lowT - startT : endT - lowT;
        if (len <= 0.0) continue;
        vec3 d = descending ? -ray.d : ray.d;
        float scale = len / float(steps * steps);
        for (int i = 0; i < steps; ++i) {
            int k = descending ? steps - i - 1 : i;
            float ds = scale * float(2 * k + 1);
            vec3 p = low + d * (scale * float(k * k) + random01(rng) * ds);
            vec3 r;
            float m;
            vec3 tau = ptExtinction(p, r, m) * ds;
            vec3 tr = exp(-tau);
            if (scatter) {
                // Integral of Beer-Lambert over a constant-density cell.
                vec3 factor = mix((1.0 - tr) / max(tau, vec3(1e-8)),
                                  1.0 - 0.5 * tau, lessThan(tau, vec3(0.001)));
                vec3 w = transmitted * (ds * factor);
                vec3 wr = w * r;
                vec3 wm = w * (0.92 * m);
                float mass = ptMass(wr + wm);
                if (mass < 1e-30) mass = 0.0;
                total += mass;
                if (mass > 0.0 && random01(rng) * total < mass)
                    e = PTScatter(p, wr / mass, wm / mass);
            }
            transmitted *= tr;
        }
    }
    // 1 / P(selected cell) = total / mass.
    e.rayleigh *= total;
    e.mie *= total;
    return e;
}

// Sample a visible GGX microfacet, using the projected disk in stretched
// view space. f*cos / p_VNDF for reflection reduces to F*G1(light).
vec3 ptVisibleNormal(vec3 v, vec2 u)
{
    float a = max(roughness, 0.001);
    vec3 vh = normalize(vec3(a * v.xy, max(0.0, v.z)));
    vec3 t = dot(vh.xy, vh.xy) > 1e-12 ? normalize(vec3(-vh.y, vh.x, 0)) : vec3(1,0,0);
    vec3 b = cross(vh, t);
    float phi = 2.0 * PI * u.x;
    vec2 disk = sqrt(u.y) * vec2(cos(phi), sin(phi));
    disk.y = mix(sqrt(max(0.0, 1.0 - disk.x * disk.x)), disk.y, 0.5 * (1.0 + vh.z));
    vec3 nh = t * disk.x + b * disk.y + vh * sqrt(max(0.0, 1.0 - dot(disk, disk)));
    return normalize(vec3(a * nh.xy, max(0.0, nh.z)));
}

PTPath ptSurface(vec3 n, vec3 v, vec3 albedo, float water, vec3 weight, inout uint rng)
{
    mat3 frame = ptFrame(n);
    float x = random01(rng);
    float y = random01(rng);
    vec3 l;
    if (random01(rng) < water) {
        vec3 h = frame * ptVisibleNormal(transpose(frame) * v, vec2(x, y));
        l = normalize(reflect(-v, h));
        weight *= seaFresnel(dot(v, h)) * seaG1(dot(n, l));
    } else {
        float phi = 2.0 * PI * x;
        l = normalize(frame * vec3(sqrt(y) * vec2(cos(phi), sin(phi)), sqrt(1.0 - y)));
        weight *= albedo;
    }
    return PTPath(n * (R + 0.002), l, weight);
}

// Depth-first traversal of the explicitly split scattering tree. A node
// may contribute a transmitted surface branch plus N spherical directions.
// Keep one parent event per level and generate its next child lazily.
// Memory is independent of the number of spherical strata.
const int PT_STACK=13;
bool ptKeep(inout PTPath ray,int depth,inout uint rng) {
    float peak=max(ray.weight.x,max(ray.weight.y,ray.weight.z));
    if(!(peak>0.0))return false;
    if(depth>=3) {
        float p=clamp(peak,0.0001,0.95);
        if(random01(rng)>=p)return false;
        ray.weight/=p;
    }
    return true;
}
vec3 offlineRadiance(vec3 ro, vec3 rd, inout uint rng)
{
    vec3 result=vec3(0);
    int count=clamp(sphereSamples,1,1024);
    int limit=clamp(maxDepth,1,12);
    PTScatter parents[PT_STACK];
    vec3 forwards[PT_STACK];
    int nextChild[PT_STACK];
    int depth=0;
    bool visit=true;
    PTPath ray=PTPath(ro,rd,vec3(1));
    while(depth>=0) {
        if(!visit) {
            if(nextChild[depth]>=count){--depth;continue;}
            int i=nextChild[depth]++;
            PTPath child=ptSphere(parents[depth],forwards[depth],i,count,rng);
            if(ptKeep(child,depth+1,rng)){ray=child;++depth;visit=true;}
            continue;
        }
        // All exits from the ray evaluation fall back to the parent.
        visit=false;nextChild[depth]=count;
            vec2 air = sphereRoots(ray.o, ray.d, ATM);
            float cover,moonT;vec3 moon=gfMoonDisc(ray.o,ray.d,cover,moonT);
            if(moonT>=0.0&&(air.y<=0.0||moonT<max(0.0,air.x))){
                if(depth==0)result+=ray.weight*moon;
                continue;
            }
            if (air.y <= 0.0) {
                
                vec3 outside = galaxy(ray.d)*(1.0-cover) + (depth==0?moon:vec3(0)) + airglow(ray.o, ray.d, 1e6);
                if (depth == 0) outside += solarRadiance(ray.d)*(1.0-cover);
                result += ray.weight * outside;
                continue;
            }
            vec2 ground = sphereRoots(ray.o, ray.d, R);
            // A sampled point within the last float ULP of sea level can
            // round just below the surface. Never march through the planet.
            bool hit = ground.y > 0.0 && dot(ray.o, ray.d) < 0.0;
            float endT = hit ? max(ground.x, 0.0) : 1e6;
            bool cloud=false;
            vec2 cloudRoots=sphereRoots(ray.o,ray.d,R+7.0);
            for(int ci=0;pc.quality.y>0 && ci<2;ci++) {
                float ct=cloudRoots[ci];
                if(ct>0.004 && ct<endT && random01(rng)<ptCloudOpacity(normalize(ray.o+ray.d*ct),ct)) {
                    endT=ct; hit=true; cloud=true; break;
                }
            }
            bool scatter = depth < limit;
            vec3 through;
            PTScatter ev = ptMedium(ray, max(0.0, air.x), min(air.y, endT),
                                    clamp(rtSteps,8,128), scatter, rng, through);

            // Airglow sits above the dense air. Keep the near-side emission
            // in front of the beam, and attenuate the distant layer.
            float nearT = clamp(-dot(ray.o, ray.d), 0.0, endT);
            if (nearT > 0.0) result += ray.weight * airglow(ray.o, ray.d, nearT);
            if (endT > nearT)
                result += through * airglow(ray.o + ray.d * nearT, ray.d, endT - nearT);
            if (!hit) {
                // The explicit light sample below already accounts for the
                // solar disk at every non-camera vertex. Avoid double counting.
                
                vec3 env = galaxy(ray.d)*(1.0-cover);
                if (depth == 0) env += solarRadiance(ray.d)*(1.0-cover)+moon;
                result += through * env;
            }
            PTPath surface = PTPath(ray.o, ray.d, vec3(0));
            if (hit) {
                vec3 n = normalize(ray.o + ray.d * endT);
                vec4 material=surfaceMap(n,endT);
                vec3 albedo=material.rgb;
                float water=oceanMask(albedo);
                vec3 p=n*(cloud?R+7.0:R+0.002);
                if(!cloud) {
                    float night=1.0-smoothstep(-0.104528,-0.008727,dot(n,sunDir));
                    result += through*material.a*night*max(pc.forward.w,0.0)*0.00018*vec3(1.0,0.70,0.36);
                }
                int lights=diskSun?clamp(pc.quality.w,1,32):1;
                for(int si=0;si<lights;si++) {
                    vec3 l;vec3 sun=ptSun(rng,l);
                    float nl=cloud?abs(dot(n,l)):max(dot(n,l),0.0);
                    vec3 brdf=cloud?vec3(0.88/(2.0*PI)):mix(albedo/PI,vec3(seaBRDF(n,-ray.d,l)),water);
                    if(nl>0.0)result+=through*sun*brdf*nl*ptSunTransmittance(p+l*0.006,l)/float(lights);
                }
                if(moonIrradiance>0.0) {
                    vec3 l=moonDir;
                    float nl=cloud?abs(dot(n,l)):max(dot(n,l),0.0);
                    vec3 brdf=cloud?vec3(0.88/(2.0*PI)):mix(albedo/PI,vec3(seaBRDF(n,-ray.d,l)),water);
                    if(nl>0.0)result+=through*SUN_POWER*moonIrradiance*brdf*nl*ptSunTransmittance(p+l*0.006,l);
                }
                if(!scatter)continue;
                if(cloud) {
                    vec3 normal=random01(rng)<0.5?n:-n;
                    float u=random01(rng),phi=2.0*PI*random01(rng);
                    vec3 l=normalize(ptFrame(normal)*vec3(sqrt(u)*vec2(cos(phi),sin(phi)),sqrt(1.0-u)));
                    surface=PTPath(p+l*0.006,l,through*0.88);
                } else surface=ptSurface(n,-ray.d,albedo,water,through,rng);
            }
            float volumeMass = ptMass(ev.rayleigh + ev.mie);
            if (volumeMass > 0.0) {
                int lights=diskSun?clamp(pc.quality.w,1,32):1;
                for(int si=0;si<lights;si++){
                    vec3 l;vec3 sun=ptSun(rng,l);
                    vec2 phase=ptPhase(dot(ray.d,l));
                    result+=(ev.rayleigh*phase.x+ev.mie*phase.y)*sun*ptSunTransmittance(ev.p,l)/float(lights);
                }
                if(moonIrradiance>0.0) {
                    vec2 phase=ptPhase(dot(ray.d,moonDir));
                    result+=(ev.rayleigh*phase.x+ev.mie*phase.y)*SUN_POWER*moonIrradiance*ptSunTransmittance(ev.p,moonDir);
                }
            }
            if(!scatter)continue;
            // Surface is a separate contribution from the volume integral.
            // Generate every spherical stratum lazily, not all on the stack.
            if(volumeMass>0.0){parents[depth]=ev;forwards[depth]=ray.d;nextChild[depth]=0;}
            if(ptKeep(surface,depth+1,rng)){ray=surface;++depth;visit=true;}
    }
    return result;
}
