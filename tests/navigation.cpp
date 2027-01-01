#include "../src/navigation.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void check(bool ok, const char* name) {
    if (!ok) {
        std::cerr << "Failure: " << name << '\n';
        std::exit(1);
    }
}

void checkFrame(const nav::Camera& cam) {
    const glm::dvec3 r = cam.right(), f = cam.forward(), u = cam.up();
    check(std::abs(glm::length(r) - 1.0) < 1e-12, "right normalized");
    check(std::abs(glm::length(u) - 1.0) < 1e-12, "up normalized");
    check(std::abs(glm::length(f) - 1.0) < 1e-12, "forward normalized");
    check(glm::distance(glm::cross(r, u), -f) < 1e-12, "camera basis orientation");
    check(std::abs(glm::length(cam.position()) - nav::radiusKm - cam.altitude()) < 1e-9,
          "geocentric distance");
}

const glm::dvec2 viewport{1280.0, 720.0};

glm::dvec2 project(const nav::Camera& cam, glm::dvec3 point) {
    const glm::dvec3 v = point - cam.position();
    const double scale = viewport.y * 0.5
                       / (cam.orthographic()?cam.orthoHalfHeight():glm::dot(cam.forward(), v)*std::tan(glm::radians(cam.fovY)*0.5));
    return 0.5 * viewport + glm::dvec2(glm::dot(cam.right(), v), -glm::dot(cam.up(), v)) * scale;
}

void orbit() {
    nav::Camera c;
    checkFrame(c);
    const auto beforeRollPosition=c.position(),beforeRollForward=c.forward(),beforeRollUp=c.up();
    c.roll(0.7);
    check(glm::distance(c.position(),beforeRollPosition)<1e-9,"map roll preserves position");
    check(glm::distance(c.forward(),beforeRollForward)<1e-12,"map roll preserves gaze");
    check(glm::distance(c.up(),beforeRollUp)>0.5,"map roll changes up");
    c.rectify();
    check(c.flightMode()==0&&glm::distance(c.up(),beforeRollUp)<1e-12,"map rectify preserves mode and north");
    check(std::abs(c.longitude() - 110.0) < 1e-10 && std::abs(c.latitude() - 24.0) < 1e-10,
          "reset coordinates");
    const glm::dvec3 point = nav::radiusKm * glm::normalize(c.position());
    const glm::dvec2 center = 0.5 * viewport;
    const glm::dvec2 p(791.0, 421.0), q(482.0, 316.0);
    c.drag(center, p, viewport);
    check(glm::distance(project(c, point), p) < 1e-8, "anchored drag");
    c.drag(p, q, viewport);
    check(glm::distance(project(c, point), q) < 1e-8, "off-center drag");
    c.scroll(3.0, q, viewport);
    check(glm::distance(project(c, point), q) < 1e-8, "anchored zoom");
    c.scroll(200.0, q, viewport);
    check(c.altitude() == nav::minHeightKm, "minimum altitude");
    check(glm::distance(project(c, point), q) < 1e-5, "surface precision");
    c.drag(q, p, viewport);
    check(glm::distance(project(c, point), p) < 1e-5, "ground drag");
    c.scroll(-200.0, center, viewport);
    check(c.altitude() == nav::maxHeightKm, "maximum altitude");
    c.drag(p, q, viewport); // both rays miss Earth
    checkFrame(c);
    c.reset(0.0, 0.0);
    c.drag(center, p, viewport);
    check(c.longitude() < 0.0 && c.latitude() > 0.0, "drag direction");
}

void orthographic(){
    nav::Camera c;c.reset(110,24,3200);c.fovY=90;c.setOrthographic(true);
    auto h=c.orthoHalfHeight();c.fovY=30;check(c.orthoHalfHeight()==h,"ortho FOV independent");c.setAltitude(3300);check(c.orthoHalfHeight()==h,"ortho altitude independent");
    const auto point=nav::radiusKm*glm::normalize(c.position());const auto center=viewport*0.5;
    glm::dvec2 p(710,385),q(630,348);c.drag(center,p,viewport);check(glm::distance(project(c,point),p)<1e-8,"ortho drag");
    c.drag(p,q,viewport);check(glm::distance(project(c,point),q)<1e-8,"ortho off-center drag");
    auto altitude=c.altitude();c.scroll(2.0,q,viewport);check(glm::distance(project(c,point),q)<1e-8,"ortho zoom anchor");check(c.altitude()==altitude,"ortho zoom does not move eye");
    c.setFlightMode(1);check(!c.orthographic(),"flight uses perspective");c.setFlightMode(0);check(c.orthographic(),"map restores ortho");
}
void flight() {
    nav::Camera c;
    c.reset(90,0,1000);
    const auto initial=c.position(),front=c.forward();
    c.setFree(true);
    check(glm::distance(c.position(),initial)<1e-9 && glm::distance(c.forward(),front)<1e-12,"flight entry");
    c.level();
    check(std::abs(glm::dot(c.forward(),glm::normalize(initial)))<1e-12,"level horizon");
    const auto heading=c.forward();
    c.roll(0.9);
    check(glm::distance(c.forward(),heading)<1e-12,"roll preserves direction");
    c.upright();
    check(glm::dot(c.up(),glm::normalize(initial))>0.999999,"roll reset");
    const auto p=c.position();const auto f=c.forward();
    c.move(0.05,0,1,0);
    check(glm::dot(glm::normalize(c.position()-p),f)>0.999999,"motion along gaze");
    c.move(0.05,0,0,0);
    check(c.actualSpeed()==0,"spectator stops");
    c.setFlightMode(2);c.level();
    c.move(0.05,0,1,0);
    auto p1=c.position();auto v=c.forward();
    c.roll(1.0);c.look(-v);
    c.move(0.05,0,0,0);
    check(glm::dot(c.position()-p1,v)>0,"spacecraft drifts independently of gaze");
    c.stop();p1=c.position();c.move(0.05,0,0,0);
    check(glm::distance(c.position(),p1)<1e-12,"stop drift");
    c.setFlightMode(3);c.level();c.move(0.05,0,1,0);p1=c.position();v=c.forward();
    c.look(-v);c.move(0.05,0,0,0);
    check(glm::dot(c.position()-p1,v)<0,"aircraft follows gaze");
    c.reset(0,0,100);c.setFree(true);c.look(-glm::normalize(c.position()));
    c.speed=32;
    for(int i=0;i<200;i++)c.move(0.1,0,1,0,4);
    check(c.altitude()>=nav::minHeightKm,"ground sphere collision");
    checkFrame(c);
    c.level();check(std::abs(glm::dot(c.forward(),glm::normalize(c.position())))<1e-12,"horizon after landing");
    c.setFree(false);checkFrame(c);
    check(glm::distance(c.forward(), -glm::normalize(c.position()))<1e-12,"back to orbit");
    c.reset(0,89.999,1000);c.setFlightMode(2);c.level();c.move(0.1,0,1,0);
    for(int i=0;i<100;i++)c.move(0.1,0,0,0);
    checkFrame(c);
}
void unlimitedFlight(){
    nav::Camera c;
    for(int mode=1;mode<=3;++mode){
        c.reset(0,0,99990);c.setFlightMode(mode);
        c.look(glm::normalize(c.position()));c.speed=32.;
        for(int i=0;i<100;i++)c.move(.1,0,1,0);
        check(c.altitude()>nav::maxHeightKm,"flight crosses former upper limit");
        c.setAltitude(384400.0);check(std::abs(c.altitude()-384400.)<1e-6,"lunar distance");
        c.setAltitude(10000000.0);check(std::abs(c.altitude()-10000000.)<1e-6,"deep space");
        c.setAltitude(std::numeric_limits<double>::infinity());check(c.altitude()==10000000.,"reject non-finite altitude");
        c.setAltitude(.001);check(c.altitude()==nav::minHeightKm,"free flight retains ground limit");
        c.setAltitude(384400.);c.setFlightMode(0);check(c.altitude()==nav::maxHeightKm,"map cap after flight");
        checkFrame(c);
    }
}
void cameraControls(){
    nav::Camera c;c.setFov(1e-19);
    check(c.fovY==nav::minFovDeg,"minimum FOV");
    c.setFov(0.0);check(c.fovY==nav::minFovDeg,"positive FOV");
    c.setFov(120.0);check(c.fovY==120.0,"maximum FOV");
    c.setFov(1000.0);check(c.fovY==120.0,"FOV clamp");
    c.setFov(90.0);c.setFlightMode(1);c.level();c.look(c.forward()+glm::normalize(c.position())*.5);
    const auto gaze=c.forward();c.roll(.8);
    c.horizonLock=true;c.applyHorizonLock();
    check(glm::distance(gaze,c.forward())<1e-12,"auto horizon preserves pitch");
    check(std::abs(glm::dot(c.right(),glm::normalize(c.position())))<1e-12,"auto horizon aligns roll");
    c.roll(.8);check(std::abs(glm::dot(c.right(),glm::normalize(c.position())))<1e-12,"roll locked");
    c.drag({500,400},{600,330},{1600,900});c.move(.05,1,0,0);
    check(std::abs(glm::dot(c.right(),glm::normalize(c.position())))<1e-12,"roll stays level through drag and travel");
    c.rectify();check(std::abs(glm::dot(c.forward(),glm::normalize(c.position())))<1e-12,"rectify horizon");
    c.setFlightMode(0);c.roll(.4);c.rectify();checkFrame(c);
}
void issOrbit(){
    const double period=86400.0/nav::issMeanMotion;
    for(double dt:{-86400.*365.,-period,0.,period,86400.*365.}){
        const auto pos=nav::issPosition(nav::issEpoch+dt);
        check(glm::length(pos)-nav::radiusKm>390.&&glm::length(pos)-nav::radiusKm<450.,"ISS altitude");
        check(std::abs(glm::degrees(std::asin(pos.y/glm::length(pos))))<=51.64,"ISS inclination");
    }
    auto a=nav::issPosition(nav::issEpoch),b=nav::issPosition(nav::issEpoch+period);
    check(glm::distance(a,b)>1000.,"Earth rotates beneath the ISS");
    nav::Camera c;c.reset();c.setFlightMode(1);c.trackPosition(a,false);c.rectify();
    c.trackPosition(b,false);check(glm::distance(c.position(),b)<1e-8,"ISS follow position");
    check(std::abs(glm::dot(c.forward(),glm::normalize(b)))<1e-12,"ISS local horizon");
    auto f=c.forward();c.trackPosition(a,true);check(glm::distance(c.forward(),f)<1e-12,"ISS inertial heading retained");
    checkFrame(c);
}
void inertialCamera() {
    const double t0=1710936000., t1=t0+3600.;
    const auto a=nav::skyBasis(t0), b=nav::skyBasis(t1);
    for(int mode=0;mode<=3;++mode){
        nav::Camera c;c.reset(110.,24.,3123.822);c.setFlightMode(mode);c.roll(.37);
        if(mode==0)c.setOrthographic(true);
        const auto position=a*c.position(), forward=a*c.forward(), up=a*c.up(), right=a*c.right();
        const auto height=c.altitude(),lon=c.longitude();
        c.rebaseInertial(t0,t1);checkFrame(c);
        check(glm::distance(b*c.position(),position)<1e-8,"inertial position");
        check(glm::distance(b*c.forward(),forward)<1e-12,"inertial heading");
        check(glm::distance(b*c.up(),up)<1e-12,"inertial roll");
        check(glm::distance(b*c.right(),right)<1e-12,"inertial right");
        check(std::abs(c.altitude()-height)<1e-8,"inertial altitude");
        check(std::abs((c.longitude()-lon)+15.041)<.002,"westward geographic camera");
        c.rebaseInertial(t1,t0);check(glm::distance(a*c.position(),position)<1e-8,"reverse time");
    }
}
void wallpaperSurface(){
    nav::Camera c;c.reset(110,24,3123.822);c.setOrthographic(true);
    const auto origin=glm::normalize(c.position());c.setSurfaceView(true);
    check(c.surfaceView()&&!c.freeFlight&&!c.orthographic(),"surface perspective only");
    check(std::abs(c.altitude()-0.1)<1e-10,"surface default altitude");
    c.drag({500,400},{900,290},{1600,900});
    checkFrame(c);
    check(glm::distance(glm::normalize(c.position()),origin)<1e-12,"surface drag fixes position");
    check(std::abs(glm::dot(c.right(),origin))<1e-12,"surface horizon is level");
    const auto p=c.position(),f=c.forward();
    c.roll(1.0);c.move(0.1,1,1,1);c.rebaseInertial(1710936000.,1710939600.);
    check(glm::distance(c.position(),p)<1e-12&&glm::distance(c.forward(),f)<1e-12,"no surface roll or flight");
    c.scroll(2,{800,450},{1600,900});
    check(c.altitude()<0.1&&glm::distance(glm::normalize(c.position()),origin)<1e-12,"surface scroll changes altitude only");
    c.look(nav::sunDirection(1710936000.));checkFrame(c);
    check(std::abs(glm::dot(c.right(),origin))<1e-12,"looking at sun remains level");
    c.setSurfaceLocation(30,90);c.drag({0,0},{500,500},{1600,900});checkFrame(c);
    c.setSurfaceView(false);check(!c.surfaceView()&&c.orthographic()&&std::abs(c.altitude()-3123.822)<1e-9,"map projection and height restored");
}
void astronomy() {
    const double utcSolar=1798761600.0;const auto solar=nav::sunDirection(utcSolar);
    const double subsolar=glm::degrees(std::atan2(solar.x,solar.z));
    check(nav::localSolarSeconds(subsolar,utcSolar)==43200,"local solar noon");
    check(nav::localSolarSeconds(subsolar+90,utcSolar)==64800,"local solar evening");
    check(nav::localSolarSeconds(subsolar-90,utcSolar)==21600,"local solar morning");
    check(nav::localSolarSeconds(subsolar+180,utcSolar)==0,"local solar midnight");
    const auto lat = [](double t) { return glm::degrees(std::asin(nav::sunDirection(t).y)); };
    const auto lon = [](double t) {
        const glm::dvec3 sun = nav::sunDirection(t);
        return glm::degrees(std::atan2(sun.x, sun.z));
    };
    check(std::abs(glm::degrees(nav::siderealAngle(946728000)) - 280.46061837) < 1e-8, "J2000 GMST");
    check(std::abs(nav::siderealAngle(946728000 + 86164.09) - nav::siderealAngle(946728000))
          < 1e-6, "sidereal day");
    check(std::abs(lat(1710903960)) < 0.04, "March equinox");
    check(std::abs(lat(1718916660) - 23.44) < 0.03, "June solstice");
    check(std::abs(lat(1734772800) + 23.44) < 0.03, "December solstice");
    check(std::abs(lon(1710936000) - 1.83) < 0.08, "March equation of time");
    check(std::abs(lon(1730635200) + 4.11) < 0.08, "November equation of time");
    check(std::abs(lon(1710936000 - 21600) - lon(1710936000) - 90.0) < 0.08, "westward Sun");
    check(glm::dot(nav::sunDirection(1710936000), nav::sunDirection(1710936000 + 43200))
          < -0.999, "day and night");

    const auto j2000 = nav::skyBasis(946728000.0);
    const double s = glm::radians(280.46061837);
    check(glm::distance(j2000[1], glm::dvec3(0, 0, 1)) < 1e-12, "celestial north");
    check(glm::distance(j2000[2], glm::dvec3(std::cos(s), std::sin(s), 0)) < 1e-12,
          "Greenwich zenith RA at J2000");
    check(glm::distance(j2000[0], glm::dvec3(-std::sin(s), std::cos(s), 0)) < 1e-12,
          "eastward RA convention");
    // The reference precession matrix is from the ERFA eraPmat76 test at
    // MJD 50123.9999. A mean-of-date vector transforms by its transpose.
    const double utc = (50123.9999 - 40587.0) * 86400.0;
    const auto sky = nav::skyBasis(utc);
    const double gmst = nav::siderealAngle(utc);
    const auto equinox = sky * glm::dvec3(-std::sin(gmst), 0, std::cos(gmst));
    check(glm::distance(equinox, glm::dvec3(0.9999995504328351, 0.0008696632209481,
                       0.0003779153474960)) < 1e-12, "equinox precession");
    check(glm::distance(sky[1], glm::dvec3(-0.0003779153474950, -0.0000001643306746,
                       0.9999999285899790)) < 1e-12, "pole precession");
    check(std::abs(glm::determinant(sky) - 1.0) < 1e-12, "sky orientation");
    const auto noon = nav::skyBasis(1710936000);
    const auto next = nav::skyBasis(1710936000 + 86164.09);
    check(glm::distance(noon[2], next[2]) < 2e-6, "sky after one sidereal day");
}
}

int main() {
    orbit();
    orthographic();
    flight();
    unlimitedFlight();
    cameraControls();
    issOrbit();
    astronomy();
    inertialCamera();
    wallpaperSurface();
    std::cout << "Orbit, free flight and solar/sidereal checks passed.\n";
}
