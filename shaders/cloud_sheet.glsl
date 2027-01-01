// NASA Blue Marble (2002) cloud mosaic, a true satellite-derived 2D texture.
// North at top, -180 to +180 degrees east, independent straight RGB and coverage.
const float GF_CLOUD_SHEET_HEIGHT_KM=7.0;
const float GF_CLOUD_SHEET_OPACITY=0.85;
vec4 gfCloudSheetRGBA(vec3 normal,vec3 rd,float distanceKm) {
    vec2 uv=gfCloudUV(normal);
    float footprint=float(textureSize(cloudMap,0).x)*pixelFootprint(distanceKm)
        /(2.0*PI*(R+GF_CLOUD_SHEET_HEIGHT_KM)*max(abs(dot(normal,rd)),0.12));
    float lod=max(0.0,log2(max(footprint,0.01)));
    float alpha=textureLod(cloudMap,uv,lod).r*GF_CLOUD_SHEET_OPACITY;
    float light=max(dot(normal,sunDir),0.0);
    vec2 irradianceUV=(vec2(0.5*dot(normal,sunDir)+0.5,0.0)*1023.0+0.5)/1024.0;
    vec3 ambient=textureLod(irradianceLUT,irradianceUV,0.0).rgb*0.85;
    const float h=GF_CLOUD_SHEET_HEIGHT_KM/(ATM-R);
    vec3 direct=rtSunDiffuse(dot(normal,sunDir),GF_CLOUD_SHEET_HEIGHT_KM,R+GF_CLOUD_SHEET_HEIGHT_KM);
    float moonLight=max(dot(normal,moonDir),0.0);
    if(moonLight>0.0&&moonIrradiance>0.0)
        direct+=moonIrradiance*moonLight*rtSolarTransmission(moonLight,h);
    vec3 rgb=vec3(0.88)*(direct+ambient);
    if((pc.quality.x&8)!=0&&alpha>0.0){
        // Global Earth-fixed full-night irradiance; local twilight modulation
        // avoids rebuilding the cache whenever the time or camera changes.
        vec2 cityUV=vec2(0.5+longitude(normal)/(2.0*PI),0.5-asin(clamp(normal.y,-1.0,1.0))/PI);
        vec3 E=textureLod(cityCloudLUT,cityUV,0.0).rgb;
        // Half of the intercepted diffuse energy exits each side of the sheet.
        rgb+=E*(0.88/(2.0*PI))*rtCityNightFactor(normal)*max(pc.forward.w,0.0);
    }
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
