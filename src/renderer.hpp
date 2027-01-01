#pragma once
#include <volk.h>
#include <glm/glm.hpp>
#include <filesystem>
#include <array>
#include <vector>
#include <string>

struct GLFWwindow;
struct Pixels;
struct Frame {
    glm::vec4 eye, forward, right, up, sun;
    glm::ivec4 quality;
    glm::uvec4 pass;
    glm::vec4 skyRotation;
    glm::vec4 environment{};
    glm::vec4 lunarCenter{}; // Earth-fixed kilometres; physical moon radius in w
};
static constexpr uint32_t FRAME_PUSH_BYTES=128;
static_assert(offsetof(Frame,environment)==FRAME_PUSH_BYTES);

struct CameraOptions {
    bool automatic=true,bloom=true,lens=true,wide=false,planetMeter=true,skyCull=true;
    float scatter=0.70f,adaptation=0.03f,lensStrength=1.0f;
    int viewMode=4;
    uint32_t skyWidth=256,skyRows=96;
};

class Renderer {
    struct Image { VkImage handle{}; VkDeviceMemory mem{}; VkImageView view{}; };
    struct Buffer { VkBuffer handle{}; VkDeviceMemory mem{}; };
    VkInstance instance{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    uint32_t family{};
    VkQueue queue{};
    VkCommandPool commands{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkDescriptorPool descPool{};
    VkDescriptorSetLayout setLayout{};
    VkDescriptorSet desc{};
    VkPipelineLayout layout{};
    VkPipeline pipelines[9]{};
    VkSampler wrap{}, clamp{};
    std::array<Image,8> textures{};
    Image liveCloud{},moonHeight{};
    bool liveCloudSelected=false;
    Image hdr{}, sdr{}, viewScatter{}, viewTrans{}, bloomDown{}, bloomUp{}, reference{}, cityCloud{};
    bool cityCloudValid=false;
    Buffer cameraState{}, environmentState{},wallpaperReadback{};
    VkDeviceSize wallpaperReadbackBytes=0;
    bool bloomValid=false,lensValid=false;
    float bloomScatter=-1.0f;
    uint32_t meterFrame=0;
    Frame skyFrame{};
    bool skyValid=false,skyFull=false,skyCullMode=true;
    uint32_t skyEpoch=0;
    float skyAspect=0.0f;
    uint32_t skyWidth=256,skyRows=96;
    uint32_t width{}, height{};
    std::filesystem::path base;
    VkSurfaceKHR surface{};
    VkSwapchainKHR chain{};
    VkExtent2D windowSize{};
    VkFormat format{};
    VkRenderPass renderPass{};
    struct BackBuffer {
        VkImage image{};
        VkImageView view{};
        VkFramebuffer fb{};
        VkSemaphore rendered{};
    };
    std::vector<BackBuffer> buffers;
    VkSemaphore available{};
    VkDescriptorSet preview{},referencePreview{};
    bool ui=false, stale=false, captureOK=false, asynchronousPresent=false;

    uint32_t memoryIndex(uint32_t types,VkMemoryPropertyFlags props);
    VkImageView imageView(VkImage,VkFormat,uint32_t levels=1);
    Image makeImage(uint32_t w,uint32_t h,VkFormat fmt,VkImageUsageFlags usage,uint32_t levels=1);
    Buffer staging(VkDeviceSize bytes,VkBufferUsageFlags usage,bool preferCached=false);
    void release(Image&);
    void release(Buffer&);
    void begin();
    void submit(VkSemaphore signal=nullptr);
    void transition(VkImage,VkImageLayout before,VkImageLayout after,
                    uint32_t level=0,uint32_t levels=1);
    void upload(uint32_t index,const char* name);
    Image uploadPixels(const Pixels& data,VkFormat fmt,uint32_t levels);
    void updateEnvironment(const Frame&);
    void makePipeline(uint32_t index,const char* file);
    void createCompute();
    void memoryBarrier(VkPipelineStageFlags srcStage,VkPipelineStageFlags dstStage,VkAccessFlags srcAccess,VkAccessFlags dstAccess);
    void createWindow(uint32_t w,uint32_t h);
    void clearWindow();
    void clearTarget();
    bool resizeSky(uint32_t w,uint32_t rows);
public:
    Renderer()=default;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    ~Renderer();
    std::string name;
    void init(const std::filesystem::path& folder,GLFWwindow* window);
    void initGui(GLFWwindow* window);
    void replaceLiveCloud(const Pixels& data);
    bool selectLiveCloud(bool enabled);
    bool hasLiveCloud() const{return liveCloud.handle!=VK_NULL_HANDLE;}
    void resizeWindow(uint32_t w,uint32_t h);
    void setAsynchronousPresent(bool enabled){if(asynchronousPresent!=enabled){asynchronousPresent=enabled;stale=true;}}
    bool target(uint32_t w,uint32_t h);
    uint64_t textureId() const { return reinterpret_cast<uint64_t>(preview); }
    // Set refresh=false to update the display curve on cached scene radiance.
    void render(const Frame& f,glm::vec4 display,bool refresh,const std::filesystem::path& screenshot={},const CameraOptions& options={},bool offline=false,bool present=true,bool scene=true);
    uint32_t traceTileCount(int directions) const;
    uint32_t traceBatch(const Frame& f,uint32_t sample,int depth,int directions,int steps,int sunSamples,uint32_t cursor,double budgetMs);
    void traceSample(const Frame& f,uint32_t sample,int depth,int directions,int steps,int sunSamples);
    void save(const std::filesystem::path& path,bool linear);
    void readWallpaper(std::vector<uint32_t>& bgra);
    void captureReference();
    void saveReference(const std::filesystem::path& path);
    float meteredEV(float compensation);
    uint64_t referenceTextureId() const {return reinterpret_cast<uint64_t>(referencePreview);}
};

