// QEMU ivshmem offscreen renderer. Only fixed pipelines and bounded vertex data
// cross the VM boundary. No guest handles, SPIR-V, paths or Vulkan structures.
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <math.h>
#include <time.h>
#include "../../src/include/kyro_gpu.h"
#include "vert.h"
#include "frag.h"

#define CHECK(call) do { VkResult rc = (call); if (rc != VK_SUCCESS) { \
    fprintf(stderr,"KyroVK: %s failed (%d)\n",#call,rc); exit(1); } } while (0)
#define COLOR VK_FORMAT_B8G8R8A8_UNORM
#define DEPTH VK_FORMAT_D32_SFLOAT

static VkDevice dev;
static VkPhysicalDevice physical;
static VkQueue queue;
static VkCommandBuffer cmd;
static VkPipelineLayout layout;
static VkPipeline pipelines[KG_PIPELINES];
static VkBuffer vertex_buffer, readback;
static kg_vertex *vertices;
static void *pixels;
static kg_draw draws[KG_MAX_DRAWS];
typedef struct { VkImage image; VkImageView view; VkDeviceMemory memory; } target;
static target color, depth;
static VkExtent2D extent;

static VkDeviceMemory allocate(VkMemoryRequirements r, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(physical,&props);
    // Prefer host-cached readback on discrete GPUs. Sequential CPU reads
    // of an uncached BAR can dominate the cost of the entire frame.
    if (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
        for (unsigned i=0; i<props.memoryTypeCount; i++) {
            unsigned cached = flags | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
            if ((r.memoryTypeBits & (1u<<i)) &&
                (props.memoryTypes[i].propertyFlags & cached) == cached) {
                flags = cached;
                break;
            }
        }
    }
    for (unsigned i=0; i<props.memoryTypeCount; i++) {
        if (!(r.memoryTypeBits & (1u<<i)) ||
            (props.memoryTypes[i].propertyFlags & flags) != flags) continue;
        VkDeviceMemory mem;
        VkMemoryAllocateInfo a = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize=r.size,.memoryTypeIndex=i};
        CHECK(vkAllocateMemory(dev,&a,NULL,&mem));
        return mem;
    }
    fprintf(stderr,"KyroVK: no suitable memory type\n");
    exit(1);
}

static void *buffer(VkBuffer *b, size_t size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=size,.usage=usage};
    CHECK(vkCreateBuffer(dev,&info,NULL,b));
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(dev,*b,&r);
    VkDeviceMemory mem = allocate(r,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev,*b,mem,0));
    void *p;
    CHECK(vkMapMemory(dev,mem,0,size,0,&p));
    return p;
}

static void resize(target *t, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    if (t->image) {
        vkDestroyImageView(dev,t->view,NULL);
        vkDestroyImage(dev,t->image,NULL);
        vkFreeMemory(dev,t->memory,NULL);
    }
    VkImageCreateInfo i = {.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType=VK_IMAGE_TYPE_2D,.format=format,.extent={extent.width,extent.height,1},
        .mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,.usage=usage};
    CHECK(vkCreateImage(dev,&i,NULL,&t->image));
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(dev,t->image,&r);
    t->memory = allocate(r,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(vkBindImageMemory(dev,t->image,t->memory,0));
    VkImageViewCreateInfo v = {.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image=t->image,.viewType=VK_IMAGE_VIEW_TYPE_2D,.format=format,
        .subresourceRange={aspect,0,1,0,1}};
    CHECK(vkCreateImageView(dev,&v,NULL,&t->view));
}

static VkShaderModule shader(const uint32_t *code, size_t bytes) {
    VkShaderModule m;
    VkShaderModuleCreateInfo i = {.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=bytes,.pCode=code};
    CHECK(vkCreateShaderModule(dev,&i,NULL,&m));
    return m;
}

static void create_pipelines(void) {
    VkPushConstantRange range[] = {{VK_SHADER_STAGE_VERTEX_BIT,0,8},{VK_SHADER_STAGE_FRAGMENT_BIT,8,8}};
    VkPipelineLayoutCreateInfo l = {.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount=2,.pPushConstantRanges=range};
    CHECK(vkCreatePipelineLayout(dev,&l,NULL,&layout));
    VkPipelineShaderStageCreateInfo stages[] = {
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,
         .module=shader(vert_code,sizeof vert_code),.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,
         .module=shader(frag_code,sizeof frag_code),.pName="main"}};
    VkVertexInputBindingDescription binding = {0,sizeof(kg_vertex),VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attrs[] = {{0,0,VK_FORMAT_R32G32B32_SFLOAT,0},
                                                {1,0,VK_FORMAT_R8G8B8A8_UNORM,12}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount=1,.pVertexBindingDescriptions=&binding,
        .vertexAttributeDescriptionCount=2,.pVertexAttributeDescriptions=attrs};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    VkPipelineViewportStateCreateInfo vp = {.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount=1,.scissorCount=1};
    VkPipelineRasterizationStateCreateInfo raster = {.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .lineWidth=1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo z = {.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthCompareOp=VK_COMPARE_OP_LESS};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask=15,
        .srcColorBlendFactor=VK_BLEND_FACTOR_SRC_ALPHA,.dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE,.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA};
    VkPipelineColorBlendStateCreateInfo cb = {.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&blend};
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount=2,.pDynamicStates=dyn};
    VkFormat fmt = COLOR;
    VkPipelineRenderingCreateInfo render = {.sType=VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount=1,.pColorAttachmentFormats=&fmt,.depthAttachmentFormat=DEPTH};
    VkGraphicsPipelineCreateInfo p = {.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext=&render,.stageCount=2,.pStages=stages,.layout=layout,.pVertexInputState=&vi,
        .pInputAssemblyState=&ia,.pViewportState=&vp,.pRasterizationState=&raster,
        .pMultisampleState=&ms,.pDepthStencilState=&z,.pColorBlendState=&cb,.pDynamicState=&ds};
    VkSpecializationMapEntry entry={0,0,sizeof(VkBool32)};
    VkBool32 gradient;
    VkSpecializationInfo spec={1,&entry,sizeof gradient,&gradient};
    stages[1].pSpecializationInfo=&spec;
    for (unsigned i=0; i<KG_PIPELINES; i++) {
        gradient = i == KG_GRADIENT;
        ia.topology = i==KG_POINTS ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        if (i==KG_LINES) ia.topology=VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        z.depthTestEnable = z.depthWriteEnable = i==KG_DEPTH;
        blend.blendEnable = i==KG_POINTS;
        CHECK(vkCreateGraphicsPipelines(dev,VK_NULL_HANDLE,1,&p,NULL,&pipelines[i]));
    }
    for (int i=0;i<2;i++) vkDestroyShaderModule(dev,stages[i].module,NULL);
}

static kg_info init(void) {
    VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName="KyroVK",.apiVersion=VK_API_VERSION_1_3};
    VkInstanceCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ci,NULL,&instance));
    VkPhysicalDevice devices[32];
    uint32_t n=32, family=0;
    CHECK(vkEnumeratePhysicalDevices(instance,&n,devices));
    VkPhysicalDeviceProperties props = {0};
    for (uint32_t i=0;i<n;i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devices[i],&p);
        if (p.apiVersion < VK_API_VERSION_1_3 ||
            (p.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
             p.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)) continue;
        VkPhysicalDeviceDynamicRenderingFeatures dr = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
        VkPhysicalDeviceFeatures2 features = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&dr};
        vkGetPhysicalDeviceFeatures2(devices[i],&features);
        if (!dr.dynamicRendering) continue;
        VkQueueFamilyProperties queues[64];
        uint32_t count=64;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i],&count,queues);
        for (unsigned j=0;j<count;j++) if (queues[j].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            physical=devices[i]; family=j; props=p;
            break;
        }
        if (props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) break;
    }
    if (!physical) {
        fprintf(stderr,"KyroVK: no hardware Vulkan 1.3 graphics queue\n");
        exit(1);
    }
    float priority=1;
    VkDeviceQueueCreateInfo q = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=family,.queueCount=1,.pQueuePriorities=&priority};
    VkPhysicalDeviceDynamicRenderingFeatures rendering = {
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,.dynamicRendering=VK_TRUE};
    VkDeviceCreateInfo d = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=&rendering,
        .queueCreateInfoCount=1,.pQueueCreateInfos=&q};
    CHECK(vkCreateDevice(physical,&d,NULL,&dev));
    vkGetDeviceQueue(dev,family,0,&queue);
    VkCommandPool pool;
    VkCommandPoolCreateInfo poolinfo = {.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,.queueFamilyIndex=family};
    CHECK(vkCreateCommandPool(dev,&poolinfo,NULL,&pool));
    VkCommandBufferAllocateInfo alloc = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=pool,.commandBufferCount=1};
    CHECK(vkAllocateCommandBuffers(dev,&alloc,&cmd));
    vertices=buffer(&vertex_buffer,KG_MAX_VERTICES*sizeof(kg_vertex),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    pixels=buffer(&readback,KG_WIDTH*KG_HEIGHT*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    create_pipelines();
    kg_info info = {.type=props.deviceType,.vendor=props.vendorID,.device=props.deviceID};
    snprintf(info.name,sizeof info.name,"%.127s",props.deviceName);
    return info;
}

static void transition(VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                       VkAccessFlags src, VkAccessFlags dst) {
    VkImageMemoryBarrier barrier = {.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask=src,.dstAccessMask=dst,.oldLayout=from,.newLayout=to,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .image=image,.subresourceRange={aspect,0,1,0,1}};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0,0,NULL,0,NULL,1,&barrier);
}

// Snapshot all untrusted ranges before validation. Only private copies are used
// for command recording, including when a guest races its own submission.
static int render(kg_bar *bar) {
    kg_frame f = bar->frame;
    if (!f.width || !f.height || f.width>KG_WIDTH || f.height>KG_HEIGHT ||
        f.draws>KG_MAX_DRAWS || f.vertices>KG_MAX_VERTICES) return 0;
    memcpy(draws,bar->draws,f.draws*sizeof(kg_draw));
    memcpy(vertices,bar->vertices,f.vertices*sizeof(kg_vertex));
    unsigned total=0;
    for (unsigned i=0;i<f.draws;i++) {
        kg_draw d=draws[i];
        if (d.mode>=KG_PIPELINES || !d.count || d.count>f.vertices-total ||
            (d.count % (d.mode==KG_POINTS ? 1 : d.mode==KG_LINES ? 2 : 3))) return 0;
        total+=d.count;
    }
    if (total!=f.vertices) return 0;
    for (unsigned i=0;i<total;i++) {
        kg_vertex v=vertices[i];
        if (!(fabsf(v.x)<1e8f && fabsf(v.y)<1e8f && isfinite(v.z))) return 0;
    }
    if (extent.width!=f.width || extent.height!=f.height) {
        extent=(VkExtent2D){f.width,f.height};
        resize(&color,COLOR,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
               VK_IMAGE_ASPECT_COLOR_BIT);
        resize(&depth,DEPTH,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd,&begin));
    transition(color.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_UNDEFINED,
               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,0,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    transition(depth.image,VK_IMAGE_ASPECT_DEPTH_BIT,VK_IMAGE_LAYOUT_UNDEFINED,
               VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,0,VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo c = {.sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView=color.view,.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,.storeOp=VK_ATTACHMENT_STORE_OP_STORE};
    const unsigned shifts[]={16,8,0,24};
    for (int i=0;i<4;i++) c.clearValue.color.float32[i]=((f.clear >> shifts[i]) & 255)/255.f;
    VkRenderingAttachmentInfo z = {.sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView=depth.view,.imageLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,.storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .clearValue.depthStencil={1,0}};
    VkRenderingInfo r = {.sType=VK_STRUCTURE_TYPE_RENDERING_INFO,.renderArea.extent=extent,
        .layerCount=1,.colorAttachmentCount=1,.pColorAttachments=&c,.pDepthAttachment=&z};
    vkCmdBeginRendering(cmd,&r);
    VkViewport viewport={0,0,f.width,f.height,0,1};
    vkCmdSetViewport(cmd,0,1,&viewport);
    vkCmdSetScissor(cmd,0,1,&r.renderArea);
    float scale[]={2.f/f.width,2.f/f.height};
    vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_VERTEX_BIT,0,sizeof scale,scale);
    uint32_t steps[]={f.dx,f.dy};
    vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_FRAGMENT_BIT,8,sizeof steps,steps);
    VkDeviceSize offset=0;
    vkCmdBindVertexBuffers(cmd,0,1,&vertex_buffer,&offset);
    unsigned first=0;
    for (unsigned i=0;i<f.draws;i++) {
        kg_draw d=draws[i];
        // Validation above guarantees complete list primitives, so adjacent
        // draws with the same pipeline can share one command without reordering.
        while (i+1<f.draws && draws[i+1].mode==d.mode) d.count+=draws[++i].count;
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipelines[d.mode]);
        vkCmdDraw(cmd,d.count,1,first,0);
        first+=d.count;
    }
    vkCmdEndRendering(cmd);
    transition(color.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy copy={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
        .imageExtent={f.width,f.height,1}};
    vkCmdCopyImageToBuffer(cmd,color.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback,1,&copy);
    VkMemoryBarrier host = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                         0,1,&host,0,NULL,0,NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    CHECK(vkQueueSubmit(queue,1,&submit,VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    memcpy(bar->pixels,pixels,(size_t)f.width*f.height*4);
    static unsigned frames;
    if (++frames==1 || frames%120==0)
        fprintf(stderr,"KyroVK: completed frame %u, %ux%u, %u vertices\n",frames,f.width,f.height,total);
    return 1;
}

static unsigned long long monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) exit(1);
    return (unsigned long long)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

int main(int argc, char **argv) {
    if (argc!=2) return 2;
    int fd=open(argv[1],O_RDWR | O_NOFOLLOW);
    struct stat s;
    if (fd<0 || fstat(fd,&s) || !S_ISREG(s.st_mode) || s.st_size!=KG_BAR_SIZE) return 2;
    kg_bar *bar=mmap(NULL,KG_BAR_SIZE,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    close(fd);
    if (bar==MAP_FAILED) return 2;
    bar->info=init();
    fprintf(stderr,"KyroVK: Vulkan on %s\n",bar->info.name);
    __atomic_store_n(&bar->magic,KG_MAGIC,__ATOMIC_RELEASE);
    unsigned idle=0;
    // A bounded opt-in trace for benchmark runs. Normal sessions do no timing.
    const char *profile=getenv("KYROVK_PROFILE_FRAMES");
    unsigned remaining=profile && !strcmp(profile,"240") ? 240 :
                       profile && !strcmp(profile,"24") ? 24 : 0;
    for (;;) {
        if (__atomic_load_n(&bar->state,__ATOMIC_ACQUIRE)!=KG_PENDING) {
            if (idle<500) idle++;
            usleep(idle>=500 ? 3000 : 150);
            continue;
        }
        idle=0;
        unsigned long long start=remaining ? monotonic_ns() : 0;
        int ok=render(bar);
        if (ok && remaining) {
            unsigned long long end=monotonic_ns();
            fprintf(stderr,"KYROVK_FRAME %llu %llu\n",start,end);
            remaining--;
        }
        __atomic_store_n(&bar->state,ok ? KG_DONE : KG_ERROR,__ATOMIC_RELEASE);
    }
}
