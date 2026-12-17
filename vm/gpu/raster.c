// SPDX-License-Identifier: GPL-2.0-only
// Device-local mode for Venus renderers without mappable external memory.
// Exercise the same compute shader as xnulinux, then read back *counts*
// through Vulkan. The separate mapped-buffer test must still pass before
// claiming CPU <-> GPU shared buffers are working.
#include <vulkan/vulkan.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "target.h"
static uint32_t width=2048, height=2048;
#define N (width * height)
#define CHUNK 16384u
#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s\n", #c); exit(1); } } while (0)
#define VK(c) do { VkResult r = (c); if (r != VK_SUCCESS) { \
    fprintf(stderr,"FAIL %s (%d) at %d\n", #c, (int)r, __LINE__); exit(1); } } while (0)

static VkPhysicalDevice physical;
static VkDevice dev;

static VkDeviceMemory local_memory(VkMemoryRequirements req)
{
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        VkMemoryPropertyFlags flags = props.memoryTypes[i].propertyFlags;
        if (!(req.memoryTypeBits & (1u << i)) ||
            !(flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
            flags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT |
                     VK_MEMORY_PROPERTY_PROTECTED_BIT))
            continue;
        VkMemoryAllocateInfo info = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = req.size, .memoryTypeIndex = i };
        VkDeviceMemory mem;
        VK(vkAllocateMemory(dev, &info, NULL, &mem));
        return mem;
    }
    fprintf(stderr, "FAIL no dedicated device-local memory type\n");
    exit(1);
}

static VkPipelineShaderStageCreateInfo shader(const char *path, VkShaderStageFlagBits stage)
{
    FILE *f = fopen(path, "rb");
    REQUIRE(f && !fseek(f, 0, SEEK_END));
    long len = ftell(f);
    REQUIRE(len > 0 && len <= 1024*1024 && !(len % 4));
    rewind(f);
    uint32_t *code = malloc(len);
    REQUIRE(code && fread(code, len, 1, f) == 1);
    fclose(f);
    VkShaderModuleCreateInfo info = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = (size_t)len, .pCode = code };
    VkShaderModule module;
    VK(vkCreateShaderModule(dev, &info, NULL, &module));
    free(code);
    return (VkPipelineShaderStageCreateInfo){
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = stage, .module = module, .pName = "main" };
}

static VkPipeline graphics(VkPipelineLayout layout, VkRenderPass pass,
                            VkPipelineShaderStageCreateInfo *stages)
{
    VkPipelineVertexInputStateCreateInfo input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport viewport = { .width = width, .height = height, .maxDepth = 1 };
    VkRect2D rect = { .extent = { width, height } };
    VkPipelineViewportStateCreateInfo view = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &rect };
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .lineWidth = 1 };
    VkPipelineMultisampleStateCreateInfo samples = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState rgba = { .colorWriteMask = 15 };
    VkPipelineColorBlendStateCreateInfo color = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &rgba };
    VkGraphicsPipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .layout = layout,
        .renderPass = pass, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &input, .pInputAssemblyState = &assembly,
        .pViewportState = &view, .pRasterizationState = &raster,
        .pMultisampleState = &samples, .pColorBlendState = &color };
    VkPipeline pipeline;
    VK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipeline));
    return pipeline;
}

int main(int argc, char **argv)
{
    REQUIRE(argc == 5 || argc == 6);
    int msl=argc==6;
    if (msl) { width=RX_WIDTH; height=RX_HEIGHT; }
    REQUIRE(!(N%CHUNK));
    uint32_t blocks=msl ? 4 : 1, queries_count=msl ? 4 : 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "ryxunx compute and raster",
        .apiVersion = msl ? VK_API_VERSION_1_2 : VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app };
    VkInstance instance;
    VK(vkCreateInstance(&ci, NULL, &instance));
    uint32_t n = 8;
    VkPhysicalDevice devices[8];
    VK(vkEnumeratePhysicalDevices(instance, &n, devices));
    for (uint32_t i = 0; i < n; ++i) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devices[i], &p);
        if (p.vendorID == 0x1002 && p.deviceID == 0x150e &&
            strstr(p.deviceName, "890M") && p.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU) {
            physical = devices[i];
            printf("device: %s (%04x:%04x)\n", p.deviceName, p.vendorID, p.deviceID);
            break;
        }
    }
    REQUIRE(physical);
    VkPhysicalDeviceFeatures feats;
    vkGetPhysicalDeviceFeatures(physical, &feats);
    REQUIRE(feats.occlusionQueryPrecise);
    VkPhysicalDeviceFeatures enabled = { .occlusionQueryPrecise = VK_TRUE };
    uint32_t family = UINT32_MAX;
    VkQueueFamilyProperties families[32];
    n = 32;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, families);
    const uint32_t needed = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    for (uint32_t i = 0; i < n; ++i)
        if ((families[i].queueFlags & needed) == needed && families[i].queueCount) {
            family = i;
            break;
        }
    REQUIRE(family != UINT32_MAX);
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qc = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dc = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc, .pEnabledFeatures = &enabled };
    VK(vkCreateDevice(physical, &dc, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, family, 0, &queue);

    VkBufferCreateInfo bc = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = N*4*blocks, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    VkBuffer buffer;
    VkMemoryRequirements req;
    VK(vkCreateBuffer(dev, &bc, NULL, &buffer));
    vkGetBufferMemoryRequirements(dev, buffer, &req);
    VkDeviceMemory data = local_memory(req);
    VK(vkBindBufferMemory(dev, buffer, data, 0));
    VkFormat fmt = msl ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
    VkImageCreateInfo ic = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D, .format = fmt, .extent = {width, height, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (msl ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0) };
    VkImage image;
    VK(vkCreateImage(dev, &ic, NULL, &image));
    vkGetImageMemoryRequirements(dev, image, &req);
    VkDeviceMemory frame = local_memory(req);
    VK(vkBindImageMemory(dev, image, frame, 0));
    VkImageViewCreateInfo iv = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
        .subresourceRange = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 } };
    VkImageView view;
    VK(vkCreateImageView(dev, &iv, NULL, &view));

    VkAttachmentDescription attachment = { .format = fmt, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &ref };
    VkRenderPassCreateInfo rc = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &sub };
    VkRenderPass pass;
    VK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkFramebufferCreateInfo fc = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = pass, .attachmentCount = 1, .pAttachments = &view,
        .width = width, .height = height, .layers = 1 };
    VkFramebuffer fb;
    VK(vkCreateFramebuffer(dev, &fc, NULL, &fb));

    VkDescriptorSetLayoutBinding bindings[4];
    for (unsigned i=0; i<blocks; ++i)
        bindings[i]=(VkDescriptorSetLayoutBinding){.binding=i,.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount=1,.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutCreateInfo sc = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = blocks, .pBindings = bindings };
    VkDescriptorSetLayout sl;
    VK(vkCreateDescriptorSetLayout(dev, &sc, NULL, &sl));
    VkPushConstantRange range = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, 8 };
    if (msl) {
        range.stageFlags |= VK_SHADER_STAGE_COMPUTE_BIT;
        range.size=44;
    }
    VkPipelineLayoutCreateInfo lc = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &sl, .pushConstantRangeCount = 1, .pPushConstantRanges = &range };
    VkPipelineLayout layout;
    VK(vkCreatePipelineLayout(dev, &lc, NULL, &layout));
    VkDescriptorPoolSize size = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, blocks };
    VkDescriptorPoolCreateInfo pool_info = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size };
    VkDescriptorPool pool;
    VK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo alloc = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &sl };
    VkDescriptorSet set;
    VK(vkAllocateDescriptorSets(dev, &alloc, &set));
    for (unsigned i=0; i<blocks; ++i) {
        VkDescriptorBufferInfo block = { buffer, i*N*4, N*4 };
        VkWriteDescriptorSet write = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = set, .dstBinding=i, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &block };
        vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
    }

    VkComputePipelineCreateInfo cc = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = shader(argv[1], VK_SHADER_STAGE_COMPUTE_BIT), .layout = layout };
    /* The translation step checks local-size specialization IDs and the
     * 44-byte single-region, zero buffer-offset push constant layout. */
    const uint32_t values[]={64,1,1,0};
    VkSpecializationMapEntry ids[]={{0,0,4},{1,4,4},{2,8,4},{3,12,4}};
    VkSpecializationInfo specialize={4,ids,sizeof(values),values};
    if (msl) cc.stage.pSpecializationInfo=&specialize;
    VkPipeline compute;
    VK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cc, NULL, &compute));
    VkPipelineShaderStageCreateInfo stages[] = {
        shader(argv[2], VK_SHADER_STAGE_VERTEX_BIT), shader(argv[3], VK_SHADER_STAGE_FRAGMENT_BIT) };
    VkPipeline draw = graphics(layout, pass, stages);
    VkPipeline metal_draw=VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo metal_stages[2]={stages[0],{0}};
    if (msl) {
        metal_stages[1]=shader(argv[5],VK_SHADER_STAGE_FRAGMENT_BIT);
        metal_draw=graphics(layout,pass,metal_stages);
    }
    VkQueryPoolCreateInfo qpi = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .queryType = VK_QUERY_TYPE_OCCLUSION, .queryCount = queries_count };
    VkQueryPool queries;
    VK(vkCreateQueryPool(dev, &qpi, NULL, &queries));
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = family };
    VkCommandPool commands;
    VK(vkCreateCommandPool(dev, &cpi, NULL, &commands));
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = commands, .commandBufferCount = 1 };
    VkCommandBuffer cmd;
    VK(vkAllocateCommandBuffers(dev, &cai, &cmd));
    VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    VK(vkBeginCommandBuffer(cmd, &begin));
    vkCmdResetQueryPool(cmd, queries, 0, queries_count);
    uint32_t seed = 0x9e3779b9u * (uint32_t)strtoul(argv[4], NULL, 10);
    uint32_t upload[CHUNK];
    for (uint32_t base = 0; base < N; base += CHUNK) {
        for (uint32_t j = 0; j < CHUNK; ++j)
            upload[j] = (base + j) ^ seed;
        vkCmdUpdateBuffer(cmd, buffer, base*4, sizeof(upload), upload);
        if (msl) {
            for (uint32_t j=0; j<CHUNK; ++j) upload[j]=0xaadc0001u-(base+j);
            vkCmdUpdateBuffer(cmd,buffer,(N+base)*4,sizeof(upload),upload);
        }
    }
    VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &barrier, 0, NULL, 0, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
    if (msl) {
        const uint32_t offsets[11]={0};
        vkCmdPushConstants(cmd,layout,range.stageFlags,0,sizeof(offsets),offsets);
        vkCmdDispatch(cmd,N/64,1,1);
    } else {
        vkCmdDispatch(cmd,1024,64,1);
    }
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 1, &barrier, 0, NULL, 0, NULL);
    VkRenderPassBeginInfo rb = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = pass, .framebuffer = fb, .renderArea = { .extent = {width, height} } };
    if (msl) {
        /* Render the two translated stages before running the independent
         * verifier. Copy every BGRA byte into the fourth storage buffer.
         * The test holds all buffers on the device, never host-mapped. */
        vkCmdBeginRenderPass(cmd,&rb,VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,metal_draw);
        vkCmdDraw(cmd,3,1,0,0);
        vkCmdEndRenderPass(cmd);
        VkImageMemoryBarrier from_color={
            .sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=image,
            .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}
        };
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&from_color);
        VkBufferImageCopy copy={.bufferOffset=N*4*3,.imageExtent={width,height,1},
            .imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}};
        vkCmdCopyImageToBuffer(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffer,1,&copy);
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        /* The second pass discards the old color attachment, but must wait
         * for the copy to finish reading it before overwriting any pixel. */
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            0,1,&barrier,0,NULL,0,NULL);
    }
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, draw);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, NULL);
    for (uint32_t i = 0; i < queries_count; ++i) {
        uint32_t args[] = { seed, i&1 ? seed % N : UINT32_MAX, i/2 };
        vkCmdPushConstants(cmd, layout,range.stageFlags, 0, msl ? sizeof(args) : 8, args);
        vkCmdBeginQuery(cmd, queries, i, VK_QUERY_CONTROL_PRECISE_BIT);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndQuery(cmd, queries, i);
    }
    vkCmdEndRenderPass(cmd);
    VK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1, .pCommandBuffers = &cmd };
    VK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    VK(vkQueueWaitIdle(queue));
    uint64_t results[4] = {0};
    VK(vkGetQueryPoolResults(dev, queries, 0, queries_count, sizeof(results), results,
                             sizeof(*results), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    printf("%s seed=%08x matching=%llu negative_control=%llu\n", msl ? "msl-words" : "raster",seed,
           (unsigned long long)results[0], (unsigned long long)results[1]);
    if (msl) {
        printf("msl-bgra seed=%08x matching=%llu negative_control=%llu\n",seed,
               (unsigned long long)results[2],(unsigned long long)results[3]);
        vkDestroyPipeline(dev,metal_draw,NULL);
        vkDestroyShaderModule(dev,metal_stages[1].module,NULL);
    }
    vkDestroyCommandPool(dev, commands, NULL);
    vkDestroyQueryPool(dev, queries, NULL);
    vkDestroyPipeline(dev, draw, NULL);
    vkDestroyPipeline(dev, compute, NULL);
    vkDestroyShaderModule(dev, cc.stage.module, NULL);
    vkDestroyShaderModule(dev, stages[0].module, NULL);
    vkDestroyShaderModule(dev, stages[1].module, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyDescriptorSetLayout(dev, sl, NULL);
    vkDestroyFramebuffer(dev, fb, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkDestroyBuffer(dev, buffer, NULL);
    vkFreeMemory(dev, data, NULL);
    vkFreeMemory(dev, frame, NULL);
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(instance, NULL);
    REQUIRE(results[0] == N && results[1] == N-1);
    REQUIRE(!msl || (results[2] == N && results[3] == N-1));
    return 0;
}
