#include "renderer.hpp"
#include "image.hpp"
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <fstream>
#include <algorithm>
#include <stdexcept>
#include <cstring>
#include <cmath>
#include <chrono>
#include <numeric>

namespace fs=std::filesystem;
static void check(VkResult r,const char* where) {
    if(r!=VK_SUCCESS) throw std::runtime_error(std::string(where)+" (VkResult "+std::to_string(r)+")");
}
#define VK(call) check((call),#call)
static constexpr auto color=VK_IMAGE_ASPECT_COLOR_BIT;
static constexpr auto general=VK_IMAGE_LAYOUT_GENERAL;
static constexpr auto sampled=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
static constexpr auto srcLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
static constexpr auto dstLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
static constexpr auto undef=VK_IMAGE_LAYOUT_UNDEFINED;

void Renderer::init(const fs::path& folder,GLFWwindow* window) {
    base=folder;
    VK(volkInitialize());
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName="Grafun Earth";
    app.apiVersion=VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo=&app;
    if(window) {
        info.ppEnabledExtensionNames=glfwGetRequiredInstanceExtensions(&info.enabledExtensionCount);
        if(!info.ppEnabledExtensionNames) throw std::runtime_error("Vulkan WSI unavailable");
    }
    VK(vkCreateInstance(&info,nullptr,&instance));
    volkLoadInstance(instance);
    if(window) VK(glfwCreateWindowSurface(instance,window,nullptr,&surface));
    uint32_t n=0;
    VK(vkEnumeratePhysicalDevices(instance,&n,nullptr));
    std::vector<VkPhysicalDevice> candidates(n);
    VK(vkEnumeratePhysicalDevices(instance,&n,candidates.data()));
    int best=-1;
    for(auto g:candidates) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(g,&props);
        if(props.apiVersion<VK_API_VERSION_1_1 || props.limits.maxImageDimension2D<8192) continue;
        int score=props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU?2:1;
        vkGetPhysicalDeviceQueueFamilyProperties(g,&n,nullptr);
        std::vector<VkQueueFamilyProperties> q(n);
        vkGetPhysicalDeviceQueueFamilyProperties(g,&n,q.data());
        for(uint32_t i=0;i<n;++i) {
            VkBool32 ok=true;
            if(surface) VK(vkGetPhysicalDeviceSurfaceSupportKHR(g,i,surface,&ok));
            if(!ok || !(q[i].queueFlags&VK_QUEUE_GRAPHICS_BIT) || !(q[i].queueFlags&VK_QUEUE_COMPUTE_BIT)) continue;
            if(score>best) { best=score; gpu=g; family=i; name=props.deviceName; }
        }
    }
    if(!gpu) throw std::runtime_error("No compatible Vulkan 1.1 GPU with 8K texture support");
    float priority=1;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex=family; qci.queueCount=1; qci.pQueuePriorities=&priority;
    const char* swap=VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    ci.queueCreateInfoCount=1; ci.pQueueCreateInfos=&qci;
    if(surface) { ci.enabledExtensionCount=1; ci.ppEnabledExtensionNames=&swap; }
    VK(vkCreateDevice(gpu,&ci,nullptr,&device));
    volkLoadDevice(device);
    vkGetDeviceQueue(device,family,0,&queue);
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex=family;
    VK(vkCreateCommandPool(device,&pool,nullptr,&commands));
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool=commands; ai.commandBufferCount=1; ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    VK(vkAllocateCommandBuffers(device,&ai,&cmd));
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK(vkCreateFence(device,&fci,nullptr,&fence));
    if(window) {
        VkSemaphoreCreateInfo s{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK(vkCreateSemaphore(device,&s,nullptr,&available));
        int w,h; glfwGetFramebufferSize(window,&w,&h);
        createWindow(w,h);
    }
    createCompute();
}

uint32_t Renderer::memoryIndex(uint32_t types,VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties p;
    vkGetPhysicalDeviceMemoryProperties(gpu,&p);
    for(uint32_t i=0;i<p.memoryTypeCount;i++)
        if((types&(1u<<i)) && (p.memoryTypes[i].propertyFlags&props)==props) return i;
    throw std::runtime_error("No suitable GPU memory type");
}
VkImageView Renderer::imageView(VkImage image,VkFormat fmt,uint32_t levels) {
    VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ci.image=image; ci.viewType=VK_IMAGE_VIEW_TYPE_2D; ci.format=fmt;
    ci.subresourceRange={color,0,levels,0,1};
    VkImageView v{};
    VK(vkCreateImageView(device,&ci,nullptr,&v));
    return v;
}
Renderer::Image Renderer::makeImage(uint32_t w,uint32_t h,VkFormat fmt,VkImageUsageFlags usage,uint32_t levels) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType=VK_IMAGE_TYPE_2D; ci.format=fmt; ci.extent={w,h,1};
    ci.mipLevels=levels; ci.arrayLayers=1; ci.samples=VK_SAMPLE_COUNT_1_BIT;
    ci.usage=usage;
    Image image;
    VK(vkCreateImage(device,&ci,nullptr,&image.handle));
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(device,image.handle,&r);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize=r.size; ai.memoryTypeIndex=memoryIndex(r.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK(vkAllocateMemory(device,&ai,nullptr,&image.mem));
    VK(vkBindImageMemory(device,image.handle,image.mem,0));
    image.view=imageView(image.handle,fmt,levels);
    return image;
}
Renderer::Buffer Renderer::staging(VkDeviceSize bytes,VkBufferUsageFlags usage,bool preferCached) {
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size=bytes; ci.usage=usage;
    Buffer b;
    VK(vkCreateBuffer(device,&ci,nullptr,&b.handle));
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(device,b.handle,&r);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize=r.size;
    ai.memoryTypeIndex=memoryIndex(r.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if(preferCached){VkPhysicalDeviceMemoryProperties props{};vkGetPhysicalDeviceMemoryProperties(gpu,&props);
        constexpr auto flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        for(uint32_t i=0;i<props.memoryTypeCount;++i)if((r.memoryTypeBits&(1u<<i))&&(props.memoryTypes[i].propertyFlags&flags)==flags){ai.memoryTypeIndex=i;break;}}
    VK(vkAllocateMemory(device,&ai,nullptr,&b.mem));
    VK(vkBindBufferMemory(device,b.handle,b.mem,0));
    return b;
}
void Renderer::release(Image& i) {
    vkDestroyImageView(device,i.view,nullptr); vkDestroyImage(device,i.handle,nullptr);
    vkFreeMemory(device,i.mem,nullptr); i={};
}
void Renderer::release(Buffer& b) {
    vkDestroyBuffer(device,b.handle,nullptr); vkFreeMemory(device,b.mem,nullptr); b={};
}
void Renderer::begin() {
    VK(vkResetCommandPool(device,commands,0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK(vkBeginCommandBuffer(cmd,&bi));
}
void Renderer::submit(VkSemaphore signal) {
    VK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    VkPipelineStageFlags wait=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if(signal) {
        si.waitSemaphoreCount=1; si.pWaitSemaphores=&available; si.pWaitDstStageMask=&wait;
        si.signalSemaphoreCount=1; si.pSignalSemaphores=&signal;
    }
    si.commandBufferCount=1; si.pCommandBuffers=&cmd;
    VK(vkResetFences(device,1,&fence));
    VK(vkQueueSubmit(queue,1,&si,fence));
    VK(vkWaitForFences(device,1,&fence,VK_TRUE,UINT64_MAX));
}
void Renderer::transition(VkImage img,VkImageLayout before,VkImageLayout after,uint32_t level,uint32_t levels) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.image=img;
    b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    b.oldLayout=before; b.newLayout=after;
    b.subresourceRange={color,level,levels,0,1};
    b.srcAccessMask=before==undef?0:VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;
    b.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0,0,nullptr,0,nullptr,1,&b);
}
void Renderer::upload(uint32_t index,const char* file) {
    auto data=loadTexture(base/"assets"/file);
    uint32_t levels=1;
    if(index<2 || index>=6) for(uint32_t x=data.width;x>1;x>>=1) ++levels;
    VkFormat fmt=(index==0 || index>=6)?VK_FORMAT_R8G8B8A8_UNORM:index==1?VK_FORMAT_R16G16B16A16_UNORM:VK_FORMAT_R32G32B32A32_SFLOAT;
    textures[index]=uploadPixels(data,fmt,levels);
}
Renderer::Image Renderer::uploadPixels(const Pixels& data,VkFormat fmt,uint32_t levels){
    Image tex=makeImage(data.width,data.height,fmt,VK_IMAGE_USAGE_SAMPLED_BIT|
        VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,levels);
    Buffer b=staging(data.bytes.size(),VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    void* mapped;
    VK(vkMapMemory(device,b.mem,0,VK_WHOLE_SIZE,0,&mapped));
    std::memcpy(mapped,data.bytes.data(),data.bytes.size());
    vkUnmapMemory(device,b.mem);
    begin();
    transition(tex.handle,undef,dstLayout,0,levels);
    VkBufferImageCopy region{};
    region.imageSubresource={color,0,0,1};
    region.imageExtent={data.width,data.height,1};
    vkCmdCopyBufferToImage(cmd,b.handle,tex.handle,dstLayout,1,&region);
    int w=data.width,h=data.height;
    for(uint32_t i=1;i<levels;++i) {
        transition(tex.handle,dstLayout,srcLayout,i-1);
        VkImageBlit blit{};
        blit.srcSubresource={color,i-1,0,1}; blit.srcOffsets[1]={w,h,1};
        w=std::max(1,w/2); h=std::max(1,h/2);
        blit.dstSubresource={color,i,0,1}; blit.dstOffsets[1]={w,h,1};
        vkCmdBlitImage(cmd,tex.handle,srcLayout,tex.handle,dstLayout,1,&blit,VK_FILTER_LINEAR);
        transition(tex.handle,srcLayout,sampled,i-1);
    }
    transition(tex.handle,dstLayout,sampled,levels-1);
    submit(); release(b);return tex;
}
bool Renderer::selectLiveCloud(bool enabled){
    enabled=enabled&&hasLiveCloud();
    if(enabled==liveCloudSelected)return enabled;
    VK(vkDeviceWaitIdle(device));
    VkDescriptorImageInfo info{wrap,enabled?liveCloud.view:textures[6].view,sampled};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=desc;write.dstBinding=12;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;write.pImageInfo=&info;
    vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    liveCloudSelected=enabled;skyValid=false;bloomValid=false;lensValid=false;
    return enabled;
}
void Renderer::replaceLiveCloud(const Pixels& data){
    if(data.width!=8192||data.height!=4096||data.bytes.size()!=size_t(data.width)*data.height)throw std::runtime_error("Invalid live cloud pixels");
    VK(vkDeviceWaitIdle(device));uint32_t levels=1;for(uint32_t x=data.width;x>1;x>>=1)++levels;
    Image fresh=uploadPixels(data,VK_FORMAT_R8_UNORM,levels),old=liveCloud;
    if(liveCloudSelected)selectLiveCloud(false);
    liveCloud=fresh;release(old);selectLiveCloud(true);
}
void Renderer::makePipeline(uint32_t i,const char* file) {
    std::ifstream in(base/"shaders"/file,std::ios::binary|std::ios::ate);
    if(!in || in.tellg()<4 || size_t(in.tellg())%4) throw std::runtime_error(std::string("Missing shader ")+file);
    std::vector<uint32_t> code(size_t(in.tellg())/4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(code.data()),code.size()*4);
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize=code.size()*4; ci.pCode=code.data();
    VkShaderModule module;
    VK(vkCreateShaderModule(device,&ci,nullptr,&module));
    VkComputePipelineCreateInfo p{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    p.layout=layout; p.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    p.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT; p.stage.module=module; p.stage.pName="main";
    VK(vkCreateComputePipelines(device,nullptr,1,&p,nullptr,&pipelines[i]));
    vkDestroyShaderModule(device,module,nullptr);
}
void Renderer::createCompute() {
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,7},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,15},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2}};
    auto descriptorType=[](uint32_t i){return (i==14||i==20)?VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:(i<2 || i==8 || i==9 || i==16 || i==17 || i==21)?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.poolSizeCount=3; pool.pPoolSizes=sizes; pool.maxSets=1;
    VK(vkCreateDescriptorPool(device,&pool,nullptr,&descPool));
    VkDescriptorSetLayoutBinding bindings[24]{};
    for(uint32_t i=0;i<24;++i) bindings[i]={i,descriptorType(i),1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sl.bindingCount=24; sl.pBindings=bindings;
    VK(vkCreateDescriptorSetLayout(device,&sl,nullptr,&setLayout));
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool=descPool; ai.descriptorSetCount=1; ai.pSetLayouts=&setLayout;
    VK(vkAllocateDescriptorSets(device,&ai,&desc));
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,FRAME_PUSH_BYTES};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount=1; pl.pSetLayouts=&setLayout;
    pl.pushConstantRangeCount=1; pl.pPushConstantRanges=&range;
    VK(vkCreatePipelineLayout(device,&pl,nullptr,&layout));
    makePipeline(0,"realtime.spv"); makePipeline(1,"display.spv"); makePipeline(2,"skyview.spv");
    makePipeline(3,"meter.spv");makePipeline(4,"meter_reduce.spv");makePipeline(5,"bloom.spv");makePipeline(6,"camera_lens.spv");makePipeline(7,"offline.spv");makePipeline(8,"city_cloud.spv");
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter=si.minFilter=VK_FILTER_LINEAR;
    si.mipmapMode=VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU=VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod=16;
    VK(vkCreateSampler(device,&si,nullptr,&wrap));
    si.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK(vkCreateSampler(device,&si,nullptr,&clamp));
    const char* names[]={"Earth_city.png","Milkway.png","transmittance.bin","ozone.bin","multiscattering.bin","sky_irradiance.bin","Clouds_source.tif","Moon.png"};
    for(uint32_t i=0;i<8;++i) upload(i,names[i]);
    // Original Grafun R8 displacement data, identical UVs to the lunar atlas.
    Pixels moonData{5760,2880,std::vector<uint8_t>(5760u*2880u)};
    std::ifstream moonFile(base/"assets"/"moon_height_r8.bin",std::ios::binary);
    if(!moonFile.read(reinterpret_cast<char*>(moonData.bytes.data()),moonData.bytes.size()))
        throw std::runtime_error("Missing or invalid Grafun lunar height map");
    uint32_t moonLevels=1;for(uint32_t w=moonData.width;w>1;w>>=1)++moonLevels;
    moonHeight=uploadPixels(moonData,VK_FORMAT_R8_UNORM,moonLevels);
    viewScatter=makeImage(skyWidth,skyRows*5,VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    viewTrans=makeImage(skyWidth,skyRows*5,VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    cityCloud=makeImage(2048,1024,VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT);
    cameraState=staging(560,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    environmentState=staging(32,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    begin();transition(viewScatter.handle,undef,general);transition(viewTrans.handle,undef,general);transition(cityCloud.handle,undef,general);
    VkClearColorValue zero{};VkImageSubresourceRange rangeClear{color,0,1,0,1};
    vkCmdClearColorImage(cmd,viewScatter.handle,general,&zero,1,&rangeClear);
    vkCmdClearColorImage(cmd,viewTrans.handle,general,&zero,1,&rangeClear);
    vkCmdFillBuffer(cmd,cameraState.handle,0,560,0);
    memoryBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
    submit();
}
void Renderer::memoryBarrier(VkPipelineStageFlags srcStage,VkPipelineStageFlags dstStage,VkAccessFlags srcAccess,VkAccessFlags dstAccess){
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};b.srcAccessMask=srcAccess;b.dstAccessMask=dstAccess;
    vkCmdPipelineBarrier(cmd,srcStage,dstStage,0,1,&b,0,nullptr,0,nullptr);
}
void Renderer::clearTarget() {
    if(preview) { ImGui_ImplVulkan_RemoveTexture(preview); preview=nullptr; }
    if(referencePreview){ImGui_ImplVulkan_RemoveTexture(referencePreview);referencePreview=nullptr;}
    release(reference);
    release(sdr); release(hdr);release(bloomDown);release(bloomUp);bloomValid=false;lensValid=false;
}
bool Renderer::target(uint32_t w,uint32_t h) {
    if(w==width && h==height) return false;
    clearTarget();
    width=w; height=h;
    auto usage=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    hdr=makeImage(w,h,VK_FORMAT_R32G32B32A32_SFLOAT,usage|VK_IMAGE_USAGE_SAMPLED_BIT);
    bloomDown=makeImage(std::max(w/2,1u),h+6,VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT);
    bloomUp=makeImage(std::max(w/2,1u),h+6,VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT);
    sdr=makeImage(w,h,VK_FORMAT_R8G8B8A8_UNORM,usage|VK_IMAGE_USAGE_SAMPLED_BIT);
    begin();
    transition(hdr.handle,undef,general);
    transition(sdr.handle,undef,general);transition(bloomDown.handle,undef,general);transition(bloomUp.handle,undef,general);
    submit();
    VkDescriptorImageInfo views[24]={{nullptr,hdr.view,general},{nullptr,sdr.view,general}};
    views[8]={nullptr,viewScatter.view,general};views[9]={nullptr,viewTrans.view,general};
    views[10]={clamp,viewScatter.view,general};views[11]={clamp,viewTrans.view,general};
    views[12]={wrap,textures[6].view,sampled};views[13]={wrap,textures[7].view,sampled};
    views[15]={clamp,hdr.view,general};views[16]={nullptr,bloomDown.view,general};views[17]={nullptr,bloomUp.view,general};
    views[18]={clamp,bloomDown.view,general};views[19]={clamp,bloomUp.view,general};
    views[21]={nullptr,cityCloud.view,general};views[22]={wrap,cityCloud.view,general};
    VkDescriptorBufferInfo cameraInfo{cameraState.handle,0,560};
    VkDescriptorBufferInfo envInfo{environmentState.handle,0,32};
    views[23]={wrap,moonHeight.view,sampled};
    VkWriteDescriptorSet writes[24]{};
    for(uint32_t i=0;i<24;i++) {
        if(i>=2 && i<8) views[i]={i<4?wrap:clamp,textures[i-2].view,sampled};
        auto& write=writes[i]; write.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet=desc; write.dstBinding=i; write.descriptorCount=1;
        write.descriptorType=(i==14||i==20)?VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:(i<2 || i==8 || i==9 || i==16 || i==17 || i==21)?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        if(i==14)write.pBufferInfo=&cameraInfo;else if(i==20)write.pBufferInfo=&envInfo;else write.pImageInfo=&views[i];
    }
    vkUpdateDescriptorSets(device,24,writes,0,nullptr);
    if(ui) preview=ImGui_ImplVulkan_AddTexture(clamp,sdr.view,general);
    return true;
}

void Renderer::createWindow(uint32_t w,uint32_t h) {
    VkSurfaceCapabilitiesKHR caps;
    VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu,surface,&caps));
    uint32_t count=0;
    VK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,surface,&count,nullptr));
    std::vector<VkSurfaceFormatKHR> fmts(count);
    VK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,surface,&count,fmts.data()));
    auto choice=std::find_if(fmts.begin(),fmts.end(),[](auto f){
        return f.colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
            (f.format==VK_FORMAT_B8G8R8A8_UNORM || f.format==VK_FORMAT_R8G8B8A8_UNORM);
    });
    if(choice==fmts.end()) throw std::runtime_error("SDR swapchain unavailable");
    format=choice->format;
    windowSize=caps.currentExtent.width!=UINT32_MAX?caps.currentExtent:VkExtent2D{w,h};
    VkSwapchainCreateInfoKHR sw{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sw.surface=surface;
    sw.minImageCount=std::max(3u,caps.minImageCount);
    if(caps.maxImageCount) sw.minImageCount=std::min(sw.minImageCount,caps.maxImageCount);
    sw.imageFormat=format; sw.imageColorSpace=choice->colorSpace; sw.imageExtent=windowSize;
    sw.imageArrayLayers=1; sw.imageUsage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    captureOK=(caps.supportedUsageFlags&VK_IMAGE_USAGE_TRANSFER_SRC_BIT)!=0;
    if(captureOK) sw.imageUsage|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    sw.preTransform=caps.currentTransform; sw.compositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sw.presentMode=VK_PRESENT_MODE_FIFO_KHR; sw.clipped=true;
    if(asynchronousPresent){
        uint32_t modesCount=0;VK(vkGetPhysicalDeviceSurfacePresentModesKHR(gpu,surface,&modesCount,nullptr));
        std::vector<VkPresentModeKHR> modes(modesCount);VK(vkGetPhysicalDeviceSurfacePresentModesKHR(gpu,surface,&modesCount,modes.data()));
        if(std::find(modes.begin(),modes.end(),VK_PRESENT_MODE_IMMEDIATE_KHR)!=modes.end())sw.presentMode=VK_PRESENT_MODE_IMMEDIATE_KHR;
        else if(std::find(modes.begin(),modes.end(),VK_PRESENT_MODE_MAILBOX_KHR)!=modes.end())sw.presentMode=VK_PRESENT_MODE_MAILBOX_KHR;
    }
    VK(vkCreateSwapchainKHR(device,&sw,nullptr,&chain));
    if(!renderPass) {
        VkAttachmentDescription att{};
        att.format=format; att.samples=VK_SAMPLE_COUNT_1_BIT;
        att.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR; att.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        att.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE; att.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att.initialLayout=undef; att.finalLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference ref{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS; sub.colorAttachmentCount=1; sub.pColorAttachments=&ref;
        VkSubpassDependency dep{};
        dep.srcSubpass=VK_SUBPASS_EXTERNAL; dep.dstSubpass=0;
        dep.srcStageMask=dep.dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount=1; rp.pAttachments=&att; rp.subpassCount=1; rp.pSubpasses=&sub;
        rp.dependencyCount=1; rp.pDependencies=&dep;
        VK(vkCreateRenderPass(device,&rp,nullptr,&renderPass));
    }
    VK(vkGetSwapchainImagesKHR(device,chain,&count,nullptr));
    std::vector<VkImage> images(count);
    VK(vkGetSwapchainImagesKHR(device,chain,&count,images.data()));
    buffers.resize(count);
    for(uint32_t i=0;i<count;i++) {
        auto& b=buffers[i]; b.image=images[i]; b.view=imageView(b.image,format);
        VkFramebufferCreateInfo f{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        f.renderPass=renderPass; f.attachmentCount=1; f.pAttachments=&b.view;
        f.width=windowSize.width; f.height=windowSize.height; f.layers=1;
        VK(vkCreateFramebuffer(device,&f,nullptr,&b.fb));
        VkSemaphoreCreateInfo s{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK(vkCreateSemaphore(device,&s,nullptr,&b.rendered));
    }
    stale=false;
}
void Renderer::initGui(GLFWwindow* window) {
    ImGui_ImplGlfw_InitForVulkan(window,true);
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion=VK_API_VERSION_1_1; info.Instance=instance; info.PhysicalDevice=gpu;
    info.Device=device; info.QueueFamily=family; info.Queue=queue;
    info.DescriptorPoolSize=16; info.RenderPass=renderPass;
    info.MinImageCount=2; info.ImageCount=uint32_t(buffers.size());
    info.MSAASamples=VK_SAMPLE_COUNT_1_BIT;
    info.CheckVkResultFn=[](VkResult r){check(r,"ImGui Vulkan");};
    if(!ImGui_ImplVulkan_Init(&info)) throw std::runtime_error("ImGui init failed");
    ui=true;
}
void Renderer::clearWindow() {
    for(auto& b:buffers) {
        vkDestroyFramebuffer(device,b.fb,nullptr);
        vkDestroyImageView(device,b.view,nullptr);
        vkDestroySemaphore(device,b.rendered,nullptr);
    }
    buffers.clear();
    if(chain) vkDestroySwapchainKHR(device,chain,nullptr);
    chain=nullptr;
}
void Renderer::resizeWindow(uint32_t w,uint32_t h) {
    if(!stale && windowSize.width==w && windowSize.height==h) return;
    VK(vkDeviceWaitIdle(device));
    clearWindow(); createWindow(w,h);
}
bool Renderer::resizeSky(uint32_t w,uint32_t rows){
    w=std::clamp(w,64u,1024u);rows=std::clamp(rows,32u,256u);
    if(w==skyWidth&&rows==skyRows)return false;
    VK(vkDeviceWaitIdle(device));
    auto usage=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    Image nextScatter=makeImage(w,5*rows,VK_FORMAT_R32G32B32A32_SFLOAT,usage);
    Image nextTrans{};
    try{nextTrans=makeImage(w,5*rows,VK_FORMAT_R32G32B32A32_SFLOAT,usage);}
    catch(...){release(nextScatter);throw;}
    begin();transition(nextScatter.handle,undef,general);transition(nextTrans.handle,undef,general);
    VkClearColorValue zero{};VkImageSubresourceRange rangeClear{color,0,1,0,1};
    vkCmdClearColorImage(cmd,nextScatter.handle,general,&zero,1,&rangeClear);
    vkCmdClearColorImage(cmd,nextTrans.handle,general,&zero,1,&rangeClear);
    transition(nextScatter.handle,general,general);transition(nextTrans.handle,general,general);submit();
    release(viewScatter);release(viewTrans);
    viewScatter=nextScatter;viewTrans=nextTrans;skyWidth=w;skyRows=rows;skyValid=false;skyFull=false;skyEpoch=0;
    VkDescriptorImageInfo infos[4]={{nullptr,viewScatter.view,general},{nullptr,viewTrans.view,general},
        {clamp,viewScatter.view,general},{clamp,viewTrans.view,general}};
    VkWriteDescriptorSet writes[4]{};
    for(uint32_t i=0;i<4;i++){
        auto& wr=writes[i];wr.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;wr.dstSet=desc;wr.dstBinding=8+i;
        wr.descriptorCount=1;wr.descriptorType=i<2?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr.pImageInfo=&infos[i];
    }
    vkUpdateDescriptorSets(device,4,writes,0,nullptr);
    return true;
}
static glm::uvec2 ptTileExtent(uint32_t width,int directions){
    uint32_t budget=std::max(64u,uint32_t(65536/std::max(1,directions*directions)));
    uint32_t x=std::max(8u,std::min((width+7u)&~7u,(budget/8u)&~7u));
    uint32_t y=std::max(8u,(budget/x/8u)*8u);
    return glm::uvec2(x,y);
}
uint32_t Renderer::traceTileCount(int directions) const {
    glm::uvec2 t=ptTileExtent(width,directions);
    return ((width+t.x-1)/t.x)*((height+t.y-1)/t.y);
}
void Renderer::traceSample(const Frame& f,uint32_t sample,int depth,int directions,int steps,int sunSamples){
    traceBatch(f,sample,depth,directions,steps,sunSamples,0,0.0);
}
void Renderer::updateEnvironment(const Frame& f){
    void* p;VK(vkMapMemory(device,environmentState.mem,0,32,0,&p));std::memcpy(p,&f.environment,16);std::memcpy(static_cast<char*>(p)+16,&f.lunarCenter,16);vkUnmapMemory(device,environmentState.mem);
}
uint32_t Renderer::traceBatch(const Frame& f,uint32_t sample,int depth,int directions,int steps,int sunSamples,uint32_t cursor,double budgetMs){
    updateEnvironment(f);
    Frame p=f;
    p.quality=glm::ivec4(depth,(f.quality.x&2)?-directions:directions,steps,sunSamples);
    glm::vec3 m;
    std::memcpy(&m,&f.pass,sizeof(m));
    const float pi=3.141592653589793f;
    float lon=std::atan2(m.x,m.z)/(2*pi)+0.5f;
    float lat=std::asin(std::clamp(m.y,-1.0f,1.0f))/pi+0.5f;
    auto quant=[](float x){return uint32_t(std::lround(std::clamp(x,0.0f,1.0f)*65535.0f));};
    p.pass.x=sample;p.pass.z=quant(lon)|(quant(lat)<<16);
    // Process only a short budget of tiles on the interactive thread.
    // Interleave the spatial order to obtain representative timing and
    // progressively update the entire image, including the first SPP.
    using TraceClock=std::chrono::steady_clock;
    const auto start=TraceClock::now();
    const auto extent=ptTileExtent(width,directions);
    const uint32_t cols=extent.x,rows=extent.y;
    const uint32_t nx=(width+cols-1)/cols,ny=(height+rows-1)/rows,total=nx*ny;
    uint32_t stride=std::max(1u,uint32_t(double(total)*0.61803398875));
    while(std::gcd(stride,total)!=1u)++stride;
    for(;cursor<total;){
        uint32_t tile=uint32_t((uint64_t(cursor)*stride)%total);
        uint32_t x=(tile%nx)*cols,y=(tile/nx)*rows;
        p.pass.y=(y<<16u)|x;
        begin();
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&desc,0,nullptr);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[7]);
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,FRAME_PUSH_BYTES,&p);
        vkCmdDispatch(cmd,(std::min(cols,width-x)+7)/8,(std::min(rows,height-y)+7)/8,1);
        transition(hdr.handle,general,general);
        submit();
        ++cursor;
        if(budgetMs>0.0 && std::chrono::duration<double,std::milli>(TraceClock::now()-start).count()>=budgetMs)break;
    }
    return cursor;
}
void Renderer::render(const Frame& f,glm::vec4 display,bool refresh,const fs::path& screenshot,const CameraOptions& options,bool offline,bool present,bool scene) {
    if(scene)updateEnvironment(f);
    if(scene && !offline && (resizeSky(options.skyWidth,options.skyRows)||skyCullMode!=options.skyCull))refresh=true;
    uint32_t ix=0;
    if(ui && present) {
        VkResult r=vkAcquireNextImageKHR(device,chain,UINT64_MAX,available,nullptr,&ix);
        if(r==VK_ERROR_OUT_OF_DATE_KHR) {
            // Complete the compute work even when presentation is skipped.
            stale=true;
        } else if(r!=VK_SUBOPTIMAL_KHR) check(r,"vkAcquireNextImageKHR");
    }
    begin();
    if(scene){
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&desc,0,nullptr);
    if(refresh && !offline) {
        if((f.quality.x&8)!=0&&!cityCloudValid){
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[8]);
            vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,FRAME_PUSH_BYTES,&f);
            vkCmdDispatch(cmd,2048/8,1024/8,1);
            transition(cityCloud.handle,general,general);
            cityCloudValid=true;
        }
        const bool domainChanged=!skyValid||glm::vec3(skyFrame.eye)!=glm::vec3(f.eye)||glm::vec3(skyFrame.sun)!=glm::vec3(f.sun)||skyFrame.quality!=f.quality||skyFrame.pass!=f.pass||skyFrame.lunarCenter!=f.lunarCenter||(skyFrame.eye.w<0.0f)!=(f.eye.w<0.0f);
        const float aspect=float(width)/float(height);
        const bool viewChanged=glm::vec3(skyFrame.forward)!=glm::vec3(f.forward)||glm::vec3(skyFrame.right)!=glm::vec3(f.right)||glm::vec3(skyFrame.up)!=glm::vec3(f.up)||skyFrame.eye.w!=f.eye.w||aspect!=skyAspect;
        if(domainChanged){
            skyFull=false;
            if(++skyEpoch>=16000000u){
                // Float alpha stores the exact integer generation. Clear
                // before wrapping so no historical texel can match it.
                transition(viewScatter.handle,general,general);
                VkClearColorValue zero{};VkImageSubresourceRange rangeClear{color,0,1,0,1};
                vkCmdClearColorImage(cmd,viewScatter.handle,general,&zero,1,&rangeClear);
                transition(viewScatter.handle,general,general);skyEpoch=1;
            }
        }
        if(domainChanged||(!skyFull&&(viewChanged||!options.skyCull||skyCullMode!=options.skyCull))){
            Frame sky=f;
            // This lane is otherwise unused by the LUT generator. The
            // original f retains the city-light gain for scene rendering.
            sky.forward.w=(options.skyCull?1.0f:-1.0f)*float(skyEpoch);
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[2]);
            vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,FRAME_PUSH_BYTES,&sky);
            vkCmdDispatch(cmd,(skyWidth+7)/8,(skyRows*((f.quality.x&1)?5:3)+7)/8,1);
            transition(viewScatter.handle,general,general);transition(viewTrans.handle,general,general);
            skyFull=!options.skyCull;
        }
        skyFrame=f;skyAspect=aspect;skyValid=true;skyCullMode=options.skyCull;
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[0]);
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,FRAME_PUSH_BYTES,&f);
        vkCmdDispatch(cmd,(width+7)/8,(height+7)/8,1);
        transition(hdr.handle,general,general);
    }
    // Camera uniforms share the existing 128-byte push range. Source
    // moon direction stays in pass; post flags and parameters replace quality.
    Frame post=f;
    post.skyRotation=display;
    post.forward.w=options.lensStrength;
    const bool lensEnabled=options.lens && f.eye.w>0.0f;
    post.quality.x=(options.automatic?1:0)|(options.bloom?2:0)|(lensEnabled?4:0)|(options.wide?8:0)|(options.planetMeter?16:0)|(glm::clamp(options.viewMode,0,4)<<5)|((f.quality.x&2)?256:0);
    post.quality.y=int(meterFrame++&3u);
    std::memcpy(&post.quality.z,&options.adaptation,4);std::memcpy(&post.quality.w,&options.scatter,4);
    auto dispatch=[&](uint32_t pipeline,const Frame& p,uint32_t x,uint32_t y){
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[pipeline]);
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,FRAME_PUSH_BYTES,&p);
        vkCmdDispatch(cmd,x,y,1);
    };
    auto syncCompute=[&](){memoryBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);};
    if(lensEnabled && (refresh || !lensValid)){
        dispatch(6,post,1,1);syncCompute();lensValid=true;
    }else if(!lensEnabled)lensValid=false;
    if(options.automatic){
        memoryBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(cmd,cameraState.handle,0,512,0);
        memoryBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        dispatch(3,post,(width+15)/16,(height+15)/16);syncCompute();
    }
    dispatch(4,post,1,1);syncCompute();

    if(options.bloom && (refresh || !bloomValid || bloomScatter!=options.scatter)){
        Frame step=post;
        for(int level=0;level<6;level++){
            step.quality.y=level;
            dispatch(5,step,(std::max(width>>(level+1),1u)+7)/8,(std::max(height>>(level+1),1u)+7)/8);
            transition(bloomDown.handle,general,general);
        }
        for(int level=5;level>=0;level--){
            step.quality.y=level|8;
            dispatch(5,step,(std::max(width>>(level+1),1u)+7)/8,(std::max(height>>(level+1),1u)+7)/8);
            transition(bloomUp.handle,general,general);
        }
        bloomValid=true;bloomScatter=options.scatter;
    }else if(!options.bloom)bloomValid=false;
    dispatch(1,post,(width+7)/8,(height+7)/8);
    transition(sdr.handle,general,general);
    } // No scene compute or postprocessing for a covered wallpaper.
    if(!ui || stale || !present) { submit(); return; }

    auto& b=buffers[ix];
    VkClearValue bg{};
    bg.color={{0.025f,0.035f,0.05f,1}};
    VkRenderPassBeginInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    ri.renderPass=renderPass; ri.framebuffer=b.fb; ri.renderArea.extent=windowSize;
    ri.clearValueCount=1; ri.pClearValues=&bg;
    vkCmdBeginRenderPass(cmd,&ri,VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(),cmd);
    vkCmdEndRenderPass(cmd);
    Buffer shot;
    if(!screenshot.empty() && captureOK) {
        shot=staging(windowSize.width*windowSize.height*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        transition(b.image,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,srcLayout);
        VkBufferImageCopy area{};
        area.imageSubresource={color,0,0,1}; area.imageExtent={windowSize.width,windowSize.height,1};
        vkCmdCopyImageToBuffer(cmd,b.image,srcLayout,shot.handle,1,&area);
        transition(b.image,srcLayout,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }
    submit(b.rendered);
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount=1; pi.pWaitSemaphores=&b.rendered;
    pi.swapchainCount=1; pi.pSwapchains=&chain; pi.pImageIndices=&ix;
    VkResult r=vkQueuePresentKHR(queue,&pi);
    if(r==VK_ERROR_OUT_OF_DATE_KHR || r==VK_SUBOPTIMAL_KHR) stale=true;
    else check(r,"vkQueuePresentKHR");
    if(shot.handle) {
        void* p;
        VK(vkMapMemory(device,shot.mem,0,VK_WHOLE_SIZE,0,&p));
        auto pixels=static_cast<uint8_t*>(p);
        if(format==VK_FORMAT_B8G8R8A8_UNORM)
            for(uint32_t i=0;i<windowSize.width*windowSize.height*4;i+=4) std::swap(pixels[i],pixels[i+2]);
        savePNG(screenshot,windowSize.width,windowSize.height,pixels);
        vkUnmapMemory(device,shot.mem); release(shot);
    }
}
float Renderer::meteredEV(float compensation){
    void* mapped=nullptr;
    VK(vkMapMemory(device,cameraState.mem,0,VK_WHOLE_SIZE,0,&mapped));
    float active=0;
    std::memcpy(&active,static_cast<char*>(mapped)+516,sizeof(float));
    vkUnmapMemory(device,cameraState.mem);
    return std::log2(0.18f)+compensation-active;
}
void Renderer::captureReference(){
    if(referencePreview){ImGui_ImplVulkan_RemoveTexture(referencePreview);referencePreview=nullptr;}
    release(reference);
    reference=makeImage(width,height,VK_FORMAT_R8G8B8A8_UNORM,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_SAMPLED_BIT);
    begin();
    transition(reference.handle,undef,dstLayout);
    transition(sdr.handle,general,srcLayout);
    VkImageCopy copy{};copy.srcSubresource={color,0,0,1};copy.dstSubresource={color,0,0,1};copy.extent={width,height,1};
    vkCmdCopyImage(cmd,sdr.handle,srcLayout,reference.handle,dstLayout,1,&copy);
    transition(sdr.handle,srcLayout,general);transition(reference.handle,dstLayout,sampled);
    submit();
    if(ui)referencePreview=ImGui_ImplVulkan_AddTexture(clamp,reference.view,sampled);
}
void Renderer::saveReference(const fs::path& path){
    if(!reference.handle)throw std::runtime_error("No comparison image");
    fs::create_directories(fs::absolute(path).parent_path());
    auto b=staging(VkDeviceSize(width)*height*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    begin();
    transition(reference.handle,sampled,srcLayout);
    VkBufferImageCopy area{};area.imageSubresource={color,0,0,1};area.imageExtent={width,height,1};
    vkCmdCopyImageToBuffer(cmd,reference.handle,srcLayout,b.handle,1,&area);
    transition(reference.handle,srcLayout,sampled);
    submit();
    void* p;VK(vkMapMemory(device,b.mem,0,VK_WHOLE_SIZE,0,&p));
    try{savePNG(path,width,height,static_cast<uint8_t*>(p));}catch(...){vkUnmapMemory(device,b.mem);release(b);throw;}
    vkUnmapMemory(device,b.mem);release(b);
}
void Renderer::save(const fs::path& path,bool linear) {
    fs::create_directories(fs::absolute(path).parent_path());
    auto b=staging(VkDeviceSize(width)*height*(linear?16:4),VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    auto im=linear?hdr.handle:sdr.handle;
    begin();
    transition(im,general,srcLayout);
    VkBufferImageCopy area{};
    area.imageSubresource={color,0,0,1}; area.imageExtent={width,height,1};
    vkCmdCopyImageToBuffer(cmd,im,srcLayout,b.handle,1,&area);
    transition(im,srcLayout,general);
    submit();
    void* p;
    VK(vkMapMemory(device,b.mem,0,VK_WHOLE_SIZE,0,&p));
    try {
        if(linear) saveHDR(path,width,height,static_cast<float*>(p));
        else savePNG(path,width,height,static_cast<uint8_t*>(p));
    } catch(...) {
        vkUnmapMemory(device,b.mem); release(b); throw;
    }
    vkUnmapMemory(device,b.mem); release(b);
}
void Renderer::readWallpaper(std::vector<uint32_t>& bgra){
    const VkDeviceSize bytes=VkDeviceSize(width)*height*4;
    if(wallpaperReadbackBytes!=bytes){release(wallpaperReadback);wallpaperReadback=staging(bytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT,true);wallpaperReadbackBytes=bytes;}
    begin();transition(sdr.handle,general,srcLayout);
    VkBufferImageCopy area{};area.imageSubresource={color,0,0,1};area.imageExtent={width,height,1};
    vkCmdCopyImageToBuffer(cmd,sdr.handle,srcLayout,wallpaperReadback.handle,1,&area);
    transition(sdr.handle,srcLayout,general);submit();
    bgra.resize(size_t(width)*height);
    void* p=nullptr;VK(vkMapMemory(device,wallpaperReadback.mem,0,bytes,0,&p));
    std::memcpy(bgra.data(),p,size_t(bytes));
    vkUnmapMemory(device,wallpaperReadback.mem);
    // Convert in cached host RAM rather than issuing millions of independent
    // CPU loads from possibly uncached GPU-visible memory.
    for(auto& v:bgra)v=0xff000000u|(v&0x0000ff00u)|((v&0xffu)<<16)|((v>>16)&0xffu);
}
Renderer::~Renderer() {
    if(device) {
        vkDeviceWaitIdle(device);
        clearTarget();
        if(ui) { ImGui_ImplVulkan_Shutdown(); ImGui_ImplGlfw_Shutdown(); }
        clearWindow();
        vkDestroySemaphore(device,available,nullptr);
        vkDestroyRenderPass(device,renderPass,nullptr);
        for(auto p:pipelines) vkDestroyPipeline(device,p,nullptr);
        vkDestroyPipelineLayout(device,layout,nullptr);
        vkDestroyDescriptorPool(device,descPool,nullptr);
        vkDestroyDescriptorSetLayout(device,setLayout,nullptr);
        vkDestroySampler(device,wrap,nullptr); vkDestroySampler(device,clamp,nullptr);
        release(viewScatter);release(viewTrans);release(cityCloud);release(cameraState);release(environmentState);release(moonHeight);release(wallpaperReadback);
        for(auto& t:textures) release(t);
        release(liveCloud);
        vkDestroyFence(device,fence,nullptr);
        vkDestroyCommandPool(device,commands,nullptr);
        vkDestroyDevice(device,nullptr);
    }
    if(surface) vkDestroySurfaceKHR(instance,surface,nullptr);
    if(instance) vkDestroyInstance(instance,nullptr);
}

