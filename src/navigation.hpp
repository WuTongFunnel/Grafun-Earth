#pragma once

#include <cmath>
#include <limits>
#include <istream>
#include <ostream>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

namespace nav {

// Earth-fixed, in kilometres. +Y is north, +Z is the prime meridian
// and +X is 90 degrees east. The globe and light never inherit camera motion.
inline constexpr double radiusKm = 6371.0;
inline constexpr double minHeightKm = 0.005;
inline constexpr double minFovDeg=1e-19,maxFovDeg=120.0;
inline constexpr double maxHeightKm = 100000.0; // map view only
// No gameplay altitude cap in flight. Reject positions beyond the numerical
// range of the single-precision rendering calculations.
inline const double maxRenderableDistanceKm=std::sqrt(double(std::numeric_limits<float>::max()))*0.125;

inline double siderealAngle(double utcUnixSeconds) {
    // Greenwich mean sidereal time. UTC approximates UT1 for the viewer.
    const double days = (utcUnixSeconds - 946728000.0) / 86400.0;
    const double t = days / 36525.0;
    return glm::radians(glm::mod(280.46061837 + 360.98564736629 * days
                           + t * t * (0.000387933 - t / 38710000.0), 360.0));
}

// Map an Earth-fixed direction to the J2000 equatorial frame of Milkway.png.
// In the returned basis X = RA 0h, Y = RA 6h and Z = celestial north.
inline glm::dmat3 skyBasis(double utcUnixSeconds) {
    const double t = (utcUnixSeconds - 946728000.0) / (36525.0 * 86400.0);
    const double arcsec = glm::radians(1.0 / 3600.0);
    const double zeta  = arcsec * t * (2306.2181 + t * (0.30188 + 0.017998 * t));
    const double z     = arcsec * t * (2306.2181 + t * (1.09468 + 0.018203 * t));
    const double theta = arcsec * t * (2004.3109 - t * (0.42665 + 0.041833 * t));
    // Apply inverse IAU 1976 precession after Earth rotation. The first
    // inverse rotation and GMST share an axis, so combine them here.
    const double a = siderealAngle(utcUnixSeconds) - z;
    const glm::dmat3 earthToDate(
        glm::dvec3(-std::sin(a), std::cos(a), 0.0),
        glm::dvec3(0.0, 0.0, 1.0),
        glm::dvec3(std::cos(a), std::sin(a), 0.0));
    const auto toEpoch = glm::angleAxis(-zeta, glm::dvec3(0, 0, 1))
                       * glm::angleAxis(theta, glm::dvec3(0, 1, 0));
    return glm::mat3_cast(toEpoch) * earthToDate;
}

inline glm::dvec3 sunDirection(double utcUnixSeconds) {
    // Solar longitude of date, including the eccentric orbit's equation
    // of centre. Right ascension minus sidereal time gives subsolar longitude.
    const double t = (utcUnixSeconds - 946728000.0) / (36525.0 * 86400.0);
    const double mean = 280.46646 + t * (36000.76983 + 0.0003032 * t);
    const double m = glm::radians(357.52911 + t * (35999.05029 - 0.0001537 * t));
    const double centre = (1.914602 - t * (0.004817 + 0.000014 * t)) * std::sin(m)
        + (0.019993 - 0.000101 * t) * std::sin(2.0 * m) + 0.000289 * std::sin(3.0 * m);
    const double omega = glm::radians(125.04 - 1934.136 * t);
    const double lambda = glm::radians(mean + centre - 0.00569 - 0.00478 * std::sin(omega));
    const double tilt = glm::radians(23.439291 - 0.0130042 * t + 0.00256 * std::cos(omega));
    const double s = siderealAngle(utcUnixSeconds);
    const double x = std::cos(tilt) * std::sin(lambda), z = std::cos(lambda);
    return {x * std::cos(s) - z * std::sin(s), std::sin(tilt) * std::sin(lambda),
            x * std::sin(s) + z * std::cos(s)};
}


// True local solar time from the exact Sun direction used by the renderer.
inline int localSolarSeconds(double longitudeDeg,double utc){
    const auto sun=sunDirection(utc);
    const double subsolar=glm::degrees(std::atan2(sun.x,sun.z));
    const double hour=glm::mod(12.0+(longitudeDeg-subsolar)/15.0,24.0);
    return int(std::lround(hour*3600.0))%86400;
}
// Low-order lunar ephemeris in Earth-fixed km; main longitude, latitude and
// distance terms. This is a visual approximation, not a precision ephemeris.
inline glm::dvec3 moonPosition(double utc) {
    const double d=(utc-946728000.0)/86400.0;
    const auto rad=[](double a){return glm::radians(std::remainder(a,360.0));};
    double L=rad(218.3164477+13.17639648*d), M=rad(134.9633964+13.06499295*d);
    double D=rad(297.8501921+12.19074912*d), F=rad(93.2720950+13.22935024*d);
    double S=rad(357.5291092+0.98560028*d);
    double lambda=L+glm::radians(6.289*sin(M)+1.274*sin(2*D-M)+0.658*sin(2*D)
        +0.214*sin(2*M)-0.186*sin(S)-0.114*sin(2*F));
    double beta=glm::radians(5.128*sin(F)+0.280*sin(M+F)+0.277*sin(M-F)
        +0.173*sin(2*D-F)+0.055*sin(2*D-M+F)+0.046*sin(2*D-M-F));
    double distance=385001.0-20905*cos(M)-3699*cos(2*D-M)-2956*cos(2*D)-570*cos(2*M);
    const double tilt=glm::radians(23.439291-0.00000036*d), sid=siderealAngle(utc);
    double x=cos(beta)*cos(lambda), y=cos(beta)*sin(lambda), z=sin(beta);
    double eqY=y*cos(tilt)-z*sin(tilt), eqZ=y*sin(tilt)+z*cos(tilt);
    return distance*glm::dvec3(eqY*cos(sid)-x*sin(sid),eqZ,eqY*sin(sid)+x*cos(sid));
}
inline double moonIrradiance(double utc) {
    const double c=glm::clamp(glm::dot(-glm::normalize(moonPosition(utc)),sunDirection(utc)),-1.0,1.0);
    const double a=acos(c);
    return 2.45e-6*glm::max(0.0,(sin(a)+(glm::pi<double>()-a)*c)/glm::pi<double>());
}

// ISS (NORAD 25544) CelesTrak GP mean elements, epoch 2027-01-01 09:46:59.937888 UTC.
// https://celestrak.org/NORAD/elements/gp.php?CATNR=25544&FORMAT=JSON
// Visual orbit model: Kepler motion + first-order J2 nodal precession.
// It is deliberately extrapolatable, not a position-accurate historical SGP4 ephemeris.
inline constexpr double issEpoch=1798796819.937888,issMeanMotion=15.50093012;
struct IssElements {double epoch,meanMotion,eccentricity,inclination,node,perigee,anomaly;};
inline IssElements issElements{issEpoch,issMeanMotion,.0006358,51.6329,38.9552,190.6818,169.4037};
inline glm::dvec3 issOrbitPoint(double utc,double fraction){
    constexpr double mu=398600.4418,j2=1.08262668e-3,eqRadius=6378.137;const auto elements=issElements;const double e=elements.eccentricity;
    const double inc=glm::radians(elements.inclination),n=elements.meanMotion*glm::two_pi<double>()/86400.;
    const double a=std::cbrt(mu/(n*n)),p=a*(1-e*e),dt=utc-elements.epoch;
    const double nodeRate=-1.5*j2*n*std::pow(eqRadius/p,2.)*std::cos(inc);
    const double node=glm::radians(elements.node)+std::remainder(nodeRate*dt,glm::two_pi<double>());
    const double m=std::remainder(glm::radians(elements.anomaly)+std::remainder(n*dt,glm::two_pi<double>())+fraction*glm::two_pi<double>(),glm::two_pi<double>());
    double E=m;for(int i=0;i<6;++i)E-=(E-e*std::sin(E)-m)/(1-e*std::cos(E));
    const double nu=std::atan2(std::sqrt(1-e*e)*std::sin(E),std::cos(E)-e);
    const double u=glm::radians(elements.perigee)+nu,rad=a*(1-e*std::cos(E));
    const double x=rad*(std::cos(node)*std::cos(u)-std::sin(node)*std::sin(u)*std::cos(inc));
    const double y=rad*(std::sin(node)*std::cos(u)+std::cos(node)*std::sin(u)*std::cos(inc));
    const double z=rad*std::sin(u)*std::sin(inc),s=siderealAngle(utc);
    // Equatorial inertial coordinates of date -> Earth-fixed +Y north,+Z Greenwich.
    return {y*std::cos(s)-x*std::sin(s),z,y*std::sin(s)+x*std::cos(s)};
}
inline glm::dvec3 issPosition(double utc){return issOrbitPoint(utc,0.0);}
inline glm::dmat3 localOrbitalBasis(glm::dvec3 n){
    n=glm::normalize(n);
    glm::dvec3 east=glm::cross(glm::dvec3(0,1,0),n);
    if(glm::dot(east,east)<1e-16)east=glm::cross(glm::dvec3(1,0,0),n);
    east=glm::normalize(east);
    return glm::dmat3(east,glm::cross(n,east),n);
}
class Camera {
    // Local axes are right, tangent heading and geocentric zenith. Transporting
    // the whole frame avoids longitude jumps and heading flips at the poles.
    glm::dquat frame_{1.0, 0.0, 0.0, 0.0};
    double height_ = 0.0;
    double orthoHalfHeightKm_=0.0;
    double pitch_ = 0.0;
    bool surfaceView_=false;
    double mapHeight_=12000.0,surfaceHeight_=0.1;
    // Orbit uses a geocentric frame. Flight uses independent Cartesian position
    // and a camera quaternion, with no constraint to the local tangent plane.
    glm::dvec3 flyPosition_{0.0},velocity_{0.0},airVelocity_{0.0};
    glm::dquat flyPose_{1.0,0.0,0.0,0.0};
    int flightMode_=1; // 1 spectator; 2 spacecraft; 3 aircraft-like
    void flyRotate(glm::dquat q){flyPose_=glm::normalize(q*flyPose_);}
    void orient(glm::dvec3 f,glm::dvec3 hintUp){
        f=glm::normalize(f);
        glm::dvec3 r=glm::cross(f,hintUp);
        if(glm::dot(r,r)<1e-16){
            r=right()-f*glm::dot(right(),f);
            if(glm::dot(r,r)<1e-16)r=glm::cross(f,std::abs(f.y)<0.9?glm::dvec3(0,1,0):glm::dvec3(1,0,0));
        }
        r=glm::normalize(r);
        flyPose_=glm::normalize(glm::quat_cast(glm::dmat3(r,glm::cross(r,f),-f)));
    }
    void travel(glm::dvec3 displacement){
        if(glm::dot(displacement,displacement)==0.0)return;
        const double inner=radiusKm+minHeightKm;
        // Segment/sphere test, so a fast spacecraft cannot tunnel through Earth.
        double a=glm::dot(displacement,displacement),b=glm::dot(flyPosition_,displacement);
        double c=glm::max(0.0,glm::dot(flyPosition_,flyPosition_)-inner*inner);
        double disc=b*b-a*c;
        if(b<0.0&&disc>=0.0){
            double t=c/(-b+std::sqrt(disc));
            if(t<=1.0){flyPosition_=glm::normalize(flyPosition_+displacement*t)*inner;stop();height_=minHeightKm;return;}
        }
        const auto next=flyPosition_+displacement;
        double r=glm::length(next);
        if(!std::isfinite(r)||r>maxRenderableDistanceKm){stop();return;}
        flyPosition_=next;
        if(r<inner){flyPosition_*=inner/r;stop();height_=minHeightKm;}
        else height_=r-radiusKm;
    }

    void rotate(const glm::dquat& increment) {
        frame_ = glm::normalize(frame_ * increment);
    }

    void pan(glm::dvec2 angle) {
        const double a = glm::length(angle);
        if (a > 0.0)
            rotate(glm::angleAxis(a, glm::dvec3(-angle.y, angle.x, 0.0) / a));
    }

    // Intersect the cursor ray in the camera's local basis, in Earth radii.
    // Rationalized near root retains metre-scale precision at low altitude.
    bool pick(glm::dvec2 cursor, glm::dvec2 viewport, glm::dvec3& hit) const {
        const glm::dvec2 xy = (cursor * 2.0 - viewport) * glm::dvec2(1.0, -1.0)
                          * (std::tan(glm::radians(fovY) * 0.5) / viewport.y);
        const double h = height_ / radiusKm;
        const double c = h * (2.0 + h);
        if(orthographicMap){
            glm::dvec2 offset=(cursor*2.0-viewport)*glm::dvec2(1.0,-1.0)*
                (orthoHalfHeight()/(radiusKm*viewport.y));
            double disc=1.0-glm::dot(offset,offset);
            if(disc<0.0)return false;
            hit=glm::dvec3(offset,std::sqrt(disc));return true;
        }
        const double disc = 1.0 - c * glm::dot(xy, xy);
        if (disc < 0.0) return false;
        const double t = c / (1.0 + h + std::sqrt(disc));
        hit = glm::dvec3(xy * t, 1.0 + h - t);
        return true;
    }

    void anchor(glm::dvec3 before, glm::dvec3 after) {
        // The inverse rotation of the camera places the original surface point
        // exactly under the new cursor. Both points are on the visible cap.
        rotate(glm::normalize(glm::dquat(1.0 + glm::dot(after, before),
                                         glm::cross(after, before))));
    }

public:
    double fovY = 48.0;  // vertical field of view in degrees
    void setFov(double degrees){if(std::isfinite(degrees))fovY=glm::clamp(degrees,minFovDeg,maxFovDeg);}
    bool horizonLock=false;
    void applyHorizonLock(){if(horizonLock&&freeFlight)upright();}
    double speed = 1.0;  // free movement multiplier
    bool freeFlight = false;
    bool orthographicMap=false;
    bool orthographic() const {return orthographicMap&&!freeFlight&&!surfaceView_;}
    bool surfaceView() const{return surfaceView_;}
    static constexpr double surfaceMaxHeightKm=100.0;
    void setSurfaceView(bool enabled){
        if(enabled==surfaceView_)return;
        if(enabled){if(freeFlight)setFree(false);mapHeight_=height_;surfaceView_=true;pitch_=0.0;setAltitude(surfaceHeight_);stop();}
        else {surfaceHeight_=height_;surfaceView_=false;pitch_=-glm::half_pi<double>();setAltitude(mapHeight_);stop();}
    }
    void setSurfaceLocation(double lonDeg,double latDeg){
        if(!surfaceView_)return;
        frame_=glm::angleAxis(glm::radians(lonDeg),glm::dvec3(0,1,0))*glm::angleAxis(-glm::radians(glm::clamp(latDeg,-90.0,90.0)),glm::dvec3(1,0,0));
        pitch_=0.0;stop();
    }
    double orthoHalfHeight() const {return orthoHalfHeightKm_>0.0?orthoHalfHeightKm_:std::sqrt(height_*(2.0*radiusKm+height_));}
    void setOrthoHalfHeight(double km){orthoHalfHeightKm_=glm::clamp(km,0.01,200000.0);}
    void setOrthographic(bool enabled){
        if(enabled && orthoHalfHeightKm_<=0.0)setOrthoHalfHeight(std::sqrt(height_*(2.0*radiusKm+height_))*std::tan(glm::radians(fovY)*0.5));
        orthographicMap=enabled;
    }

    Camera() { reset(); }

    void reset(double lonDeg = 110.0, double latDeg = 24.0, double altKm = 12000.0) {
        freeFlight=false;surfaceView_=false;pitch_=-glm::half_pi<double>();stop();
        frame_ = glm::angleAxis(glm::radians(lonDeg), glm::dvec3(0, 1, 0))
               * glm::angleAxis(-glm::radians(glm::clamp(latDeg, -90.0, 90.0)), glm::dvec3(1, 0, 0));
        setAltitude(altKm);
        speed=1.0;flightMode_=1;
    }
    int flightMode() const {return freeFlight?flightMode_:0;}
    // Re-express the entire camera (and world-space flight velocity) in the
    // Earth-fixed frame of the new epoch, preserving its J2000 pose.
    void rebaseInertial(double oldUtc,double newUtc){
        if(oldUtc==newUtc||surfaceView_)return;
        const auto transform=glm::transpose(skyBasis(newUtc))*skyBasis(oldUtc);
        const auto rotation=glm::normalize(glm::quat_cast(transform));
        frame_=glm::normalize(rotation*frame_);
        if(freeFlight){flyPosition_=transform*flyPosition_;flyRotate(rotation);velocity_=transform*velocity_;}
    }
    double actualSpeed() const{return glm::length(velocity_);}
    double assignedSpeed() const{return glm::clamp(0.60*height_,0.003,25000.0)*speed;}
    void stop(){velocity_=glm::dvec3(0);airVelocity_=glm::dvec3(0);}
    void setFree(bool enabled) {
        if(enabled&&surfaceView_)setSurfaceView(false);
        if(enabled==freeFlight)return;
        if(enabled){
            flyPosition_=position();
            flyPose_=glm::normalize(glm::quat_cast(glm::dmat3(right(),up(),-forward())));
            freeFlight=true;applyHorizonLock();
        }else{
            // Preserve the current position and camera's projected up direction
            // as the map's north-up frame, then point back at Earth's centre.
            glm::dvec3 n=glm::normalize(flyPosition_),t=up()-n*glm::dot(up(),n);
            if(glm::dot(t,t)<1e-16)t=glm::dvec3(0,1,0)-n*n.y;
            if(glm::dot(t,t)<1e-16)t=glm::dvec3(0,0,1)-n*n.z;
            t=glm::normalize(t);
            frame_=glm::normalize(glm::quat_cast(glm::dmat3(glm::cross(t,n),t,n)));
            freeFlight=false;pitch_=-glm::half_pi<double>();height_=glm::clamp(height_,minHeightKm,maxHeightKm);
        }
        stop();
    }
    void setFlightMode(int mode){
        if(mode==0){setSurfaceView(false);setFree(false);return;}
        setFree(true);mode=glm::clamp(mode,1,3);
        if(mode!=flightMode_){stop();flightMode_=mode;}
    }
    void look(glm::dvec3 direction) {
        if(glm::dot(direction,direction)<1e-16)return;
        if(surfaceView_){
            const auto n=glm::normalize(position()),f=glm::normalize(direction);
            auto tangent=f-n*glm::dot(f,n);
            if(glm::dot(tangent,tangent)>1e-16){tangent=glm::normalize(tangent);frame_=glm::normalize(glm::quat_cast(glm::dmat3(glm::cross(tangent,n),tangent,n)));}
            pitch_=glm::clamp(std::asin(glm::clamp(glm::dot(f,n),-1.0,1.0)),glm::radians(-89.0),glm::radians(89.0));return;
        }
        setFree(true);orient(direction,glm::normalize(position()));
    }
    // End = level the horizon, preserving the horizontal heading and position.
    void level() {
        if(surfaceView_){pitch_=0.0;return;}
        setFree(true);
        const auto n=glm::normalize(position());auto d=forward()-n*glm::dot(forward(),n);
        if(glm::dot(d,d)<1e-16)d=up()-n*glm::dot(up(),n);
        if(glm::dot(d,d)<1e-16)d=glm::cross(n,right());
        orient(d,n);
    }
    // Remove roll only, preserving the viewing direction (even at the poles).
    void upright(){if(freeFlight)orient(forward(),glm::normalize(position()));}
    void roll(double angle){
        if(angle==0.0||surfaceView_||(freeFlight&&horizonLock))return;
        if(freeFlight)flyRotate(glm::angleAxis(angle,forward()));
        else rotate(glm::angleAxis(-angle,glm::dvec3(0,0,1)));
    }
    void rectify(){
        if(surfaceView_)level();
        else if(freeFlight)level();
        else {
            // The geographic north tangent is the map's canonical up.
            auto n=glm::normalize(position());
            auto north=glm::dvec3(0,1,0)-n*n.y;
            if(glm::dot(north,north)<1e-16)north=glm::dvec3(0,0,1)-n*n.z;
            north=glm::normalize(north);
            frame_=glm::normalize(glm::quat_cast(glm::dmat3(glm::cross(north,n),north,n)));
        }
    }
    void setAltitude(double km) {
        if(!std::isfinite(km))return;
        if(freeFlight){
            if(km+radiusKm>maxRenderableDistanceKm)return;
            height_=glm::max(km,minHeightKm);
        }else height_=glm::clamp(km,minHeightKm,surfaceView_?surfaceMaxHeightKm:maxHeightKm);
        if(surfaceView_)surfaceHeight_=height_;
        if(freeFlight){flyPosition_=glm::normalize(flyPosition_)*(radiusKm+height_);stop();}
    }
    // Move the observer to the simulated satellite; retain either local or
    // Earth-frame orientation (inertial rebasing is done by the time controller).
    void trackPosition(glm::dvec3 target,bool inertial){
        if(!freeFlight)setFree(true);
        if(glm::distance(flyPosition_,target)<1e-9){stop();return;}
        if(!inertial){
            const auto transform=localOrbitalBasis(target)*glm::transpose(localOrbitalBasis(flyPosition_));
            flyRotate(glm::normalize(glm::quat_cast(transform)));
        }
        flyPosition_=target;height_=glm::length(target)-radiusKm;stop();applyHorizonLock();
    }
    // Serialize only stable camera state, not retained motion/velocity.
    void saveState(std::ostream& out)const{
        out<<freeFlight<<" "<<surfaceView_<<" "<<orthographicMap<<" "<<horizonLock<<" "<<flightMode_<<" "<<fovY<<" "<<speed<<" "<<height_<<" "<<orthoHalfHeightKm_<<" "<<pitch_<<" "<<mapHeight_<<" "<<surfaceHeight_
            <<" "<<frame_.w<<" "<<frame_.x<<" "<<frame_.y<<" "<<frame_.z<<" "<<flyPosition_.x<<" "<<flyPosition_.y<<" "<<flyPosition_.z<<" "<<flyPose_.w<<" "<<flyPose_.x<<" "<<flyPose_.y<<" "<<flyPose_.z;
    }
    bool loadState(std::istream& in){
        Camera v=*this;
        if(!(in>>v.freeFlight>>v.surfaceView_>>v.orthographicMap>>v.horizonLock>>v.flightMode_>>v.fovY>>v.speed>>v.height_>>v.orthoHalfHeightKm_>>v.pitch_>>v.mapHeight_>>v.surfaceHeight_>>v.frame_.w>>v.frame_.x>>v.frame_.y>>v.frame_.z>>v.flyPosition_.x>>v.flyPosition_.y>>v.flyPosition_.z>>v.flyPose_.w>>v.flyPose_.x>>v.flyPose_.y>>v.flyPose_.z))return false;
        if(!std::isfinite(v.fovY)||!std::isfinite(v.speed)||!std::isfinite(v.height_)||!std::isfinite(v.orthoHalfHeightKm_)||!std::isfinite(v.pitch_)||!std::isfinite(v.mapHeight_)||!std::isfinite(v.surfaceHeight_))return false;
        const double a=glm::length(v.frame_),b=glm::length(v.flyPose_);
        if(!(a>1e-8&&a<1e8&&b>1e-8&&b<1e8)||v.freeFlight&&v.surfaceView_)return false;
        v.frame_=glm::normalize(v.frame_);v.flyPose_=glm::normalize(v.flyPose_);
        v.setFov(v.fovY);v.speed=glm::clamp(v.speed,.025,32.);v.flightMode_=glm::clamp(v.flightMode_,1,3);
        v.mapHeight_=glm::clamp(v.mapHeight_,minHeightKm,maxHeightKm);v.surfaceHeight_=glm::clamp(v.surfaceHeight_,minHeightKm,surfaceMaxHeightKm);
        v.orthoHalfHeightKm_=glm::clamp(v.orthoHalfHeightKm_,0.0,200000.0);
        if(v.freeFlight){const double rad=glm::length(v.flyPosition_);if(!(rad>=radiusKm+minHeightKm-1e-7&&rad<=maxRenderableDistanceKm))return false;v.height_=rad-radiusKm;}
        else{v.height_=glm::clamp(v.height_,minHeightKm,v.surfaceView_?surfaceMaxHeightKm:maxHeightKm);v.pitch_=v.surfaceView_?glm::clamp(v.pitch_,glm::radians(-89.),glm::radians(89.)):-glm::half_pi<double>();}
        v.stop();*this=v;return true;
    }
    double altitude() const {return height_;}
    glm::dvec3 position() const {return freeFlight?flyPosition_:frame_*glm::dvec3(0,0,radiusKm+height_);}
    glm::dvec3 right() const {return freeFlight?flyPose_*glm::dvec3(1,0,0):frame_*glm::dvec3(1,0,0);}
    glm::dvec3 forward() const {
        return freeFlight?flyPose_*glm::dvec3(0,0,-1):frame_*glm::dvec3(0,std::cos(pitch_),std::sin(pitch_));
    }
    glm::dvec3 up() const {return freeFlight?flyPose_*glm::dvec3(0,1,0):glm::cross(right(),forward());}
    double longitude() const {
        const glm::dvec3 p = position();
        return glm::degrees(std::atan2(p.x, p.z));
    }
    double latitude() const {
        const glm::dvec3 p = position();
        return glm::degrees(std::atan2(p.y, std::hypot(p.x, p.z)));
    }

    // Cursor inputs are relative to the rendered viewport, origin top left.
    void drag(glm::dvec2 prevPx, glm::dvec2 nowPx, glm::dvec2 viewportPx) {
        if (viewportPx.y <= 0.0 || prevPx == nowPx) return;
        const glm::dvec2 d = (nowPx - prevPx) / viewportPx.y;
        if(surfaceView_){
            const double sensitivity=2.0*glm::radians(fovY);
            rotate(glm::angleAxis(-d.x*sensitivity,glm::dvec3(0,0,1)));
            pitch_=glm::clamp(pitch_-d.y*sensitivity,glm::radians(-89.0),glm::radians(89.0));
            return;
        }
        if (freeFlight) {
            const double sensitivity = 2.0 * glm::radians(fovY);
            flyRotate(glm::angleAxis(-d.x*sensitivity,up()));
            flyRotate(glm::angleAxis(-d.y*sensitivity,right()));applyHorizonLock();
            return;
        }
        glm::dvec3 a, b;
        if (pick(prevPx, viewportPx, a) && pick(nowPx, viewportPx, b))
            anchor(a, b);
        else
            pan(glm::dvec2(-d.x, d.y) * glm::min(3.0,
                (orthographic()?2.0*orthoHalfHeight():2.0*std::tan(glm::radians(fovY)*0.5)*height_)/radiusKm));
    }

    void scroll(double ticks, glm::dvec2 cursorPx, glm::dvec2 viewportPx) {
        if (ticks == 0.0 || viewportPx.y <= 0.0) return;
        if(surfaceView_){setAltitude(height_*std::exp(-0.22*ticks));return;}
        if (freeFlight) {
            speed = glm::clamp(speed * std::exp(0.25 * ticks), 0.025, 32.0);
            return;
        }
        glm::dvec3 a, b;
        const bool hit = pick(cursorPx, viewportPx, a);
        if(orthographic()){
            const double before=orthoHalfHeight();setOrthoHalfHeight(before*std::exp(-0.30*ticks));
            if(orthoHalfHeight()!=before && hit && pick(cursorPx,viewportPx,b))anchor(a,b);
            return;
        }
        const double oldHeight = height_;
        setAltitude(height_ * std::exp(-0.30 * ticks));
        if (height_ != oldHeight && hit && pick(cursorPx, viewportPx, b))
            anchor(a, b);
    }

    // In the map view keep the previous anchored spherical navigation.
    // In flight, W/S follows camera forward, R/F follows camera up.
    void move(double dtSec,double strafe,double advance,double rise,double boost=1.0){
        if(dtSec<=0.0||surfaceView_)return;
        double dt=glm::min(dtSec,0.1);
        glm::dvec3 keys(strafe,advance,rise);
        keys/=glm::max(1.0,glm::length(keys));
        if(!freeFlight){
            if(keys==glm::dvec3(0))return;
            const auto motion=keys*(dt*boost);
            const double v=glm::min(2500.0,0.60*height_);
            pan(glm::dvec2(motion)*(v/(radiusKm+height_)));
            if(rise!=0.0)setAltitude(height_*std::exp(0.8*motion.z));
            return;
        }
        double v=assignedSpeed()*boost;
        auto toWorld=[&](glm::dvec3 local){return right()*local.x+forward()*local.y+up()*local.z;};
        if(flightMode_==1){
            velocity_=toWorld(keys)*v;
        }else if(flightMode_==2){
            // Inertial spacecraft: acceleration is local, velocity stays in
            // world coordinates even if camera direction changes.
            velocity_+=toWorld(keys)*(v*dt);
            double mag=glm::length(velocity_);if(mag>v*4.0&&mag>0.0&&keys!=glm::dvec3(0))velocity_*=v*4.0/mag;
        }else{
            // Aircraft-like inertia: the retained movement follows the camera.
            airVelocity_+=keys*(v*dt);
            double mag=glm::length(airVelocity_);if(mag>v*4.0&&mag>0.0&&keys!=glm::dvec3(0))airVelocity_*=v*4.0/mag;
            velocity_=toWorld(airVelocity_);
        }
        travel(velocity_*dt);applyHorizonLock();
    }
};

} // namespace nav
