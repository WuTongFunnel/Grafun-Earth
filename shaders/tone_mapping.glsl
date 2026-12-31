// View transforms ported from Grafun 26.4.1 final.fsh. Original attribution retained.
#ifndef GF_FILMIC_SLOPE
#define GF_FILMIC_SLOPE 0.88
#endif
#ifndef GF_FILMIC_TOE
#define GF_FILMIC_TOE 0.55
#endif
#ifndef GF_FILMIC_SHOULDER
#define GF_FILMIC_SHOULDER 0.26
#endif
#ifndef GF_FILMIC_BLACK_CLIP
#define GF_FILMIC_BLACK_CLIP 0.0
#endif
#ifndef GF_FILMIC_WHITE_CLIP
#define GF_FILMIC_WHITE_CLIP 0.04
#endif
// Linear Rec.709/sRGB <-> ACES AP1 working primaries.
// These transforms are part of the Filmic working-space conversion,
// not a creative color grade.
const mat3 gfLinearSRGBToAP1 = mat3(
     0.6130974,  0.0701937,  0.0206156,
     0.3395231,  0.9163539,  0.1095698,
     0.0473795,  0.0134524,  0.8698146
);
const mat3 gfAP1ToLinearSRGB = mat3(
     1.70505097, -0.13025637, -0.02400337,
    -0.62179200,  1.14080469, -0.12896901,
    -0.08325897, -0.01054832,  1.15297238
);

float gfFilmicCurve(float x)
{
    if (x <= 0.0)
        return 0.0;

    const float slope = GF_FILMIC_SLOPE;
    const float toe = GF_FILMIC_TOE;
    const float shoulder = GF_FILMIC_SHOULDER;
    const float blackClip = GF_FILMIC_BLACK_CLIP;
    const float whiteClip = GF_FILMIC_WHITE_CLIP;

    float toeScale = 1.0 + blackClip - toe;
    float shoulderScale = 1.0 + whiteClip - shoulder;

    // Preserve 18% linear gray as the curve's reference match.
    const float inMatch = 0.18;
    const float outMatch = 0.18;

    float toeMatch;
    if (toe > 0.8)
    {
        toeMatch = (1.0 - toe - outMatch) / slope
                 + log2(inMatch) * 0.30102999566;
    }
    else
    {
        float bt = (outMatch + blackClip) / toeScale - 1.0;
        bt = clamp(bt, -0.99999, 0.99999);
        toeMatch = log2(inMatch) * 0.30102999566
                 - 0.5 * log((1.0 + bt) / (1.0 - bt))
                 * (toeScale / slope);
    }

    float straightMatch = (1.0 - toe) / slope - toeMatch;
    float shoulderMatch = shoulder / slope - straightMatch;
    float logColor = log2(max(x, 1e-8)) * 0.30102999566;

    float straightColor = slope * (logColor + straightMatch);
    float toeExp = clamp(
        (-2.0 * slope / toeScale) * (logColor - toeMatch),
        -80.0, 80.0
    );
    float shoulderExp = clamp(
        (2.0 * slope / shoulderScale) * (logColor - shoulderMatch),
        -80.0, 80.0
    );

    float toeColor = -blackClip
                   + (2.0 * toeScale) / (1.0 + exp(toeExp));
    float shoulderColor = (1.0 + whiteClip)
                        - (2.0 * shoulderScale)
                        / (1.0 + exp(shoulderExp));

    float fromToe = (logColor < toeMatch) ? toeColor : straightColor;
    float fromShoulder = (logColor > shoulderMatch)
                       ? shoulderColor : straightColor;

    float matchSpan = shoulderMatch - toeMatch;
    float t = abs(matchSpan) > 1e-6
            ? clamp((logColor - toeMatch) / matchSpan, 0.0, 1.0)
            : 0.0;

    if (shoulderMatch < toeMatch)
        t = 1.0 - t;

    // Smoothly join toe, linear section, and shoulder.
    t = t * t * (3.0 - 2.0 * t);

    return clamp(mix(fromToe, fromShoulder, t), 0.0, 1.0);
}

vec3 gfCameraFilmic(vec3 hdr)
{
    vec3 c = max(hdr, vec3(0.0));

    // Evaluate the Filmic curve in AP1.
    c = max(gfLinearSRGBToAP1 * c, vec3(0.0));
    c = vec3(
        gfFilmicCurve(c.r),
        gfFilmicCurve(c.g),
        gfFilmicCurve(c.b)
    );

    // Return linear display-primary RGB. No additional saturation grade.
    return clamp(gfAP1ToLinearSRGB * c, vec3(0.0), vec3(1.0));
}

// AgX real-time view transform in Rec.2020, with the analytic base contrast.
// Base sigmoid: https://github.com/bWFuanVzYWth/AgX (MIT).
// Rec.2020 inset/outset: Filament / three.js real-time AgX.
// https://github.com/mrdoob/three.js/blob/dev/src/renderers/shaders/ShaderChunk/tonemapping_pars_fragment.glsl.js
// Input and returned output are both linear Rec.709 RGB.
vec3 gfAgXCurve3(vec3 v)
{
    const float threshold = 0.6060606060606061;
    const float aUp = 69.86278913545539;
    const float aDown = 59.507875;
    const float bUp = 13.0 / 4.0;
    const float bDown = 3.0;
    const float cUp = -4.0 / 13.0;
    const float cDown = -1.0 / 3.0;

    vec3 mask = step(v, vec3(threshold));
    vec3 a = mix(vec3(aUp), vec3(aDown), mask);
    vec3 b = mix(vec3(bUp), vec3(bDown), mask);
    vec3 c = mix(vec3(cUp), vec3(cDown), mask);
    return 0.5 + ((-2.0 * threshold) + 2.0 * v)
         * pow(1.0 + a * pow(abs(v - threshold), b), c);
}

vec3 gfAgXFitted(vec3 hdr)
{
    const float minEV = -12.473931188332413;
    const float maxEV = 4.026068811667588;
    const float dynamicRange = maxEV - minEV;

    // Column-major matrices; Rec.709 <-> Rec.2020 share D65 white.
    const mat3 to2020 = mat3(
        0.6274040, 0.0690973, 0.0163914,
        0.3292820, 0.9195404, 0.0880133,
        0.0433136, 0.0113623, 0.8955953
    );
    const mat3 to709 = mat3(
        1.6604910, -0.1245505, -0.0181508,
       -0.5876411,  1.1328999, -0.1005789,
       -0.0728499, -0.0083494,  1.1187297
    );
    const mat3 inset2020 = mat3(
        0.8566271533, 0.1373189729, 0.1118982130,
        0.0951212405, 0.7612419906, 0.0767994186,
        0.0482516061, 0.1014390365, 0.8113023684
    );
    const mat3 outset2020 = mat3(
        1.1271005818, -0.1413297635, -0.1413297635,
       -0.1106066431,  1.1578237022, -0.1106066431,
       -0.0164939387, -0.0164939387,  1.2519364066
    );
    // Fold the linear input transforms into one matrix at compile time.
    const mat3 inputMat = inset2020 * to2020;
    vec3 c = inputMat * max(hdr, vec3(0.0));
    vec3 logC = (log2(max(c, vec3(2e-10))) - minEV) / dynamicRange;
    vec3 toneC = clamp(logC, vec3(0.0), vec3(1.0));
    vec3 encoded2020 = outset2020 * gfAgXCurve3(toneC);

    // AgX's sigmoid uses a gamma-2.2 reference display domain. Linearize
    // before returning from Rec.2020 to Rec.709, then map into the SDR gamut.
    vec3 linear2020 = pow(max(encoded2020, vec3(0.0)), vec3(2.2));
    return clamp(to709 * linear2020, vec3(0.0), vec3(1.0));
}

// ACES 1.x RRT + SDR ODT real-time fit by Stephen Hill (MIT).
// https://github.com/TheRealMJP/BakingLab/blob/master/BakingLab/ACES.hlsl
// Includes AP1 and D60 adaptation plus RRT/ODT saturation. This remains
// a compact fit, not a full ACES 2.0 reference output transform.
vec3 gfACESFitted(vec3 hdr)
{
    const mat3 inputMat = mat3(
        0.59719, 0.07600, 0.02840,
        0.35458, 0.90834, 0.13383,
        0.04823, 0.01566, 0.83777
    );
    const mat3 outputMat = mat3(
         1.60475, -0.10208, -0.00327,
        -0.53108,  1.10813, -0.07276,
        -0.07367, -0.00605,  1.07602
    );
    vec3 v = inputMat * max(hdr, vec3(0.0));
    vec3 numerator = v * (v + 0.0245786) - 0.000090537;
    vec3 denominator = v * (0.983729 * v + 0.4329510) + 0.238081;
    return clamp(outputMat * (numerator / denominator), vec3(0.0), vec3(1.0));
}
