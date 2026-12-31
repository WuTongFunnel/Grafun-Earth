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
