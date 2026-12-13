#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEST_DIR="$ROOT_DIR/build/vulkan-test"
LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"

mkdir -p "$TEST_DIR"

cat > "$TEST_DIR/vk_x64_gui.c" << 'EOF'
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t VkFlags;
typedef uint32_t VkBool32;
typedef uint64_t VkDeviceSize;
typedef void *VkInstance;
typedef void *VkPhysicalDevice;
typedef void *VkDevice;
typedef void *VkQueue;
typedef void *VkCommandBuffer;
typedef uint64_t VkSurfaceKHR;
typedef uint64_t VkSwapchainKHR;
typedef uint64_t VkImage;
typedef uint64_t VkCommandPool;
typedef uint64_t VkSemaphore;
typedef uint64_t VkFence;

typedef int32_t VkResult;
#define VK_SUCCESS 0
#define VK_STRUCTURE_TYPE_APPLICATION_INFO 0
#define VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO 1
#define VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO 2
#define VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO 3
#define VK_STRUCTURE_TYPE_SUBMIT_INFO 4
#define VK_STRUCTURE_TYPE_FENCE_CREATE_INFO 8
#define VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO 9
#define VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO 39
#define VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO 40
#define VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO 42
#define VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER 45
#define VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR 1000009000
#define VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR 1000001000
#define VK_STRUCTURE_TYPE_PRESENT_INFO_KHR 1000001001
#define VK_API_VERSION_1_1 ((1U << 22) | (1U << 12))
#define VK_QUEUE_GRAPHICS_BIT 0x1
#define VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT 0x10
#define VK_IMAGE_USAGE_TRANSFER_DST_BIT 0x2
#define VK_IMAGE_ASPECT_COLOR_BIT 0x1
#define VK_IMAGE_LAYOUT_UNDEFINED 0
#define VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL 7
#define VK_IMAGE_LAYOUT_PRESENT_SRC_KHR 1000001002
#define VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT 0x1
#define VK_PIPELINE_STAGE_TRANSFER_BIT 0x1000
#define VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT 0x2000
#define VK_ACCESS_TRANSFER_WRITE_BIT 0x1000
#define VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT 0x2
#define VK_COMMAND_BUFFER_LEVEL_PRIMARY 0
#define VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT 0x1
#define VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR 0x1
#define VK_SHARING_MODE_EXCLUSIVE 0
#define VK_PRESENT_MODE_FIFO_KHR 2

typedef struct { uint32_t sType; const void *pNext; const char *pApp; uint32_t appVer; const char *pEng; uint32_t engVer; uint32_t apiVer; } VkApplicationInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; const VkApplicationInfo *pAppInfo; uint32_t layerCount; const char *const *ppLayers; uint32_t extCount; const char *const *ppExts; } VkInstanceCreateInfo;
typedef struct { uint32_t apiVersion, driverVersion, vendorID, deviceID, deviceType; char deviceName[256]; uint8_t uuid[16]; uint8_t limits[504]; uint8_t sparse[20]; } VkPhysicalDeviceProperties;
typedef struct { uint32_t queueFlags, queueCount, timestampValidBits; uint32_t minImageTransferGranularity[3]; } VkQueueFamilyProperties;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; uint32_t queueFamilyIndex, queueCount; const float *pQueuePriorities; } VkDeviceQueueCreateInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; uint32_t queueCreateInfoCount; const VkDeviceQueueCreateInfo *pQueueCreateInfos; uint32_t layerCount; const char *const *ppLayers; uint32_t extCount; const char *const *ppExts; const void *pFeatures; } VkDeviceCreateInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; HINSTANCE hinstance; HWND hwnd; } VkWin32SurfaceCreateInfoKHR;
typedef struct { uint32_t width, height; } VkExtent2D;
typedef struct { uint32_t minImageCount, maxImageCount; VkExtent2D currentExtent, minImageExtent, maxImageExtent; uint32_t maxImageArrayLayers, supportedTransforms, currentTransform, supportedCompositeAlpha, supportedUsageFlags; } VkSurfaceCapabilitiesKHR;
typedef struct { uint32_t format, colorSpace; } VkSurfaceFormatKHR;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; VkSurfaceKHR surface; uint32_t minImageCount, imageFormat, imageColorSpace; VkExtent2D imageExtent; uint32_t imageArrayLayers, imageUsage, imageSharingMode, queueFamilyIndexCount; const uint32_t *pQueueFamilyIndices; uint32_t preTransform, compositeAlpha, presentMode; VkBool32 clipped; VkSwapchainKHR oldSwapchain; } VkSwapchainCreateInfoKHR;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; uint32_t queueFamilyIndex; } VkCommandPoolCreateInfo;
typedef struct { uint32_t sType; const void *pNext; VkCommandPool pool; uint32_t level, count; } VkCommandBufferAllocateInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; } VkSemaphoreCreateInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; } VkFenceCreateInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; const void *pInheritance; } VkCommandBufferBeginInfo;
typedef struct { float float32[4]; } VkClearColorValue;
typedef struct { uint32_t aspectMask, baseMipLevel, levelCount, baseArrayLayer, layerCount; } VkImageSubresourceRange;
typedef struct { uint32_t sType; const void *pNext; uint32_t srcAccessMask, dstAccessMask, oldLayout, newLayout, srcQF, dstQF; VkImage image; VkImageSubresourceRange range; } VkImageMemoryBarrier;
typedef struct { uint32_t sType; const void *pNext; uint32_t waitSemCount; const VkSemaphore *pWaitSems; const VkFlags *pWaitStages; uint32_t cmdCount; const VkCommandBuffer *pCmds; uint32_t sigSemCount; const VkSemaphore *pSigSems; } VkSubmitInfo;
typedef struct { uint32_t sType; const void *pNext; uint32_t waitSemCount; const VkSemaphore *pWaitSems; uint32_t scCount; const VkSwapchainKHR *pSwapchains; const uint32_t *pImageIndices; VkResult *pResults; } VkPresentInfoKHR;

typedef void *(*PFN_vkGetInstanceProcAddr)(VkInstance, const char *);
static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE prev, LPSTR cmd, int show) {
    HMODULE vk = LoadLibraryA("vulkan-1.dll");
    if (!vk) { printf("FAIL: LoadLibrary vulkan-1.dll\n"); return 1; }
    auto gipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(vk, "vkGetInstanceProcAddr");
    if (!gipa) { printf("FAIL: GetProcAddress vkGetInstanceProcAddr\n"); return 2; }

    auto vkCreateInstance = (VkResult(*)(const VkInstanceCreateInfo*, const void*, VkInstance*))gipa(NULL, "vkCreateInstance");
    const char *instExts[] = {"VK_KHR_surface", "VK_KHR_win32_surface"};
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "PocketPcVkTest", 1, "PocketPc", 1, VK_API_VERSION_1_1};
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 2, instExts};
    VkInstance inst = NULL;
    VkResult r = vkCreateInstance(&ici, NULL, &inst);
    if (r != VK_SUCCESS) { printf("FAIL: vkCreateInstance=%d\n", r); return 3; }

    auto vkEnumPhys = (VkResult(*)(VkInstance, uint32_t*, VkPhysicalDevice*))gipa(inst, "vkEnumeratePhysicalDevices");
    auto vkGetProps = (void(*)(VkPhysicalDevice, VkPhysicalDeviceProperties*))gipa(inst, "vkGetPhysicalDeviceProperties");
    auto vkGetQFP = (void(*)(VkPhysicalDevice, uint32_t*, VkQueueFamilyProperties*))gipa(inst, "vkGetPhysicalDeviceQueueFamilyProperties");
    auto vkCreateDev = (VkResult(*)(VkPhysicalDevice, const VkDeviceCreateInfo*, const void*, VkDevice*))gipa(inst, "vkCreateDevice");
    auto vkCreateWin32Surface = (VkResult(*)(VkInstance, const VkWin32SurfaceCreateInfoKHR*, const void*, VkSurfaceKHR*))gipa(inst, "vkCreateWin32SurfaceKHR");
    auto vkGetSurfCaps = (VkResult(*)(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR*))gipa(inst, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    auto vkGetSurfFmts = (VkResult(*)(VkPhysicalDevice, VkSurfaceKHR, uint32_t*, VkSurfaceFormatKHR*))gipa(inst, "vkGetPhysicalDeviceSurfaceFormatsKHR");

    uint32_t pdCount = 4; VkPhysicalDevice pds[4]{};
    r = vkEnumPhys(inst, &pdCount, pds);
    if (r != VK_SUCCESS || pdCount == 0) { printf("FAIL: vkEnumeratePhysicalDevices=%d count=%u\n", r, pdCount); return 4; }
    VkPhysicalDeviceProperties props{};
    vkGetProps(pds[0], &props);
    printf("Vulkan GPU: %s (vendor=0x%04x device=0x%04x)\n", props.deviceName, props.vendorID, props.deviceID);
    fflush(stdout);

    WNDCLASSA wc{}; wc.lpfnWndProc = wnd_proc; wc.hInstance = hInst; wc.lpszClassName = "VkTestWnd";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowA("VkTestWnd", "Pocket-Pc Vulkan x86_64 GPU Test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              40, 40, 640, 480, NULL, NULL, hInst, NULL);
    if (!hwnd) { printf("FAIL: CreateWindowA\n"); return 5; }

    VkWin32SurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, NULL, 0, hInst, hwnd};
    VkSurfaceKHR surf = 0;
    if ((r = vkCreateWin32Surface(inst, &sci, NULL, &surf)) != VK_SUCCESS) {
        printf("FAIL: vkCreateWin32SurfaceKHR=%d\n", r); return 6;
    }

    uint32_t qfCount = 8; VkQueueFamilyProperties qfps[8]{};
    vkGetQFP(pds[0], &qfCount, qfps);
    uint32_t qfIdx = 0;
    for (uint32_t i = 0; i < qfCount; i++) {
        if (qfps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qfIdx = i; break; }
    }
    float prio = 1.0f;
    const char *devExts[] = {"VK_KHR_swapchain"};
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, qfIdx, 1, &prio};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qci, 0, NULL, 1, devExts, NULL};
    VkDevice dev = NULL;
    if ((r = vkCreateDev(pds[0], &dci, NULL, &dev)) != VK_SUCCESS) {
        printf("FAIL: vkCreateDevice=%d\n", r); return 7;
    }

    auto gdpa = (void*(*)(VkDevice, const char*))gipa(inst, "vkGetDeviceProcAddr");
    auto vkGetQueue = (void(*)(VkDevice, uint32_t, uint32_t, VkQueue*))gdpa(dev, "vkGetDeviceQueue");
    auto vkCreateSwapchain = (VkResult(*)(VkDevice, const VkSwapchainCreateInfoKHR*, const void*, VkSwapchainKHR*))gdpa(dev, "vkCreateSwapchainKHR");
    auto vkGetSwapImages = (VkResult(*)(VkDevice, VkSwapchainKHR, uint32_t*, VkImage*))gdpa(dev, "vkGetSwapchainImagesKHR");
    auto vkAcquireNext = (VkResult(*)(VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence, uint32_t*))gdpa(dev, "vkAcquireNextImageKHR");
    auto vkQueuePresent = (VkResult(*)(VkQueue, const VkPresentInfoKHR*))gdpa(dev, "vkQueuePresentKHR");
    auto vkCreatePool = (VkResult(*)(VkDevice, const VkCommandPoolCreateInfo*, const void*, VkCommandPool*))gdpa(dev, "vkCreateCommandPool");
    auto vkAllocCmd = (VkResult(*)(VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer*))gdpa(dev, "vkAllocateCommandBuffers");
    auto vkCreateSem = (VkResult(*)(VkDevice, const VkSemaphoreCreateInfo*, const void*, VkSemaphore*))gdpa(dev, "vkCreateSemaphore");
    auto vkCreateFence = (VkResult(*)(VkDevice, const VkFenceCreateInfo*, const void*, VkFence*))gdpa(dev, "vkCreateFence");
    auto vkWaitFences = (VkResult(*)(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t))gdpa(dev, "vkWaitForFences");
    auto vkResetFences = (VkResult(*)(VkDevice, uint32_t, const VkFence*))gdpa(dev, "vkResetFences");
    auto vkBeginCmd = (VkResult(*)(VkCommandBuffer, const VkCommandBufferBeginInfo*))gdpa(dev, "vkBeginCommandBuffer");
    auto vkEndCmd = (VkResult(*)(VkCommandBuffer))gdpa(dev, "vkEndCommandBuffer");
    auto vkCmdBarrier = (void(*)(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t, const void*, uint32_t, const void*, uint32_t, const VkImageMemoryBarrier*))gdpa(dev, "vkCmdPipelineBarrier");
    auto vkCmdClearColor = (void(*)(VkCommandBuffer, VkImage, uint32_t, const VkClearColorValue*, uint32_t, const VkImageSubresourceRange*))gdpa(dev, "vkCmdClearColorImage");
    auto vkQueueSubmit = (VkResult(*)(VkQueue, uint32_t, const VkSubmitInfo*, VkFence))gdpa(dev, "vkQueueSubmit");

    VkSurfaceCapabilitiesKHR caps{};
    vkGetSurfCaps(pds[0], surf, &caps);
    uint32_t fmtCount = 8; VkSurfaceFormatKHR fmts[8]{};
    vkGetSurfFmts(pds[0], surf, &fmtCount, fmts);

    VkSwapchainCreateInfoKHR swci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, NULL, 0, surf,
        caps.minImageCount > 0 ? caps.minImageCount : 2,
        fmts[0].format, fmts[0].colorSpace,
        caps.currentExtent.width ? caps.currentExtent : VkExtent2D{640, 480},
        1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_SHARING_MODE_EXCLUSIVE, 0, NULL, caps.currentTransform, VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_PRESENT_MODE_FIFO_KHR, 1, 0};
    VkSwapchainKHR swapchain = 0;
    if ((r = vkCreateSwapchain(dev, &swci, NULL, &swapchain)) != VK_SUCCESS) {
        printf("FAIL: vkCreateSwapchainKHR=%d\n", r); return 8;
    }

    uint32_t imgCount = 4; VkImage imgs[4]{};
    vkGetSwapImages(dev, swapchain, &imgCount, imgs);
    printf("Swapchain created: %ux%u (%u images, fmt=%u)\n", swci.imageExtent.width, swci.imageExtent.height, imgCount, swci.imageFormat);
    fflush(stdout);

    VkQueue queue = NULL; vkGetQueue(dev, qfIdx, 0, &queue);
    VkCommandPool pool = 0; VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qfIdx};
    vkCreatePool(dev, &pci, NULL, &pool);
    VkCommandBuffer cmdBuf = NULL; VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    vkAllocCmd(dev, &cai, &cmdBuf);
    VkSemaphore imgAvail = 0, renderDone = 0; VkSemaphoreCreateInfo sci2{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vkCreateSem(dev, &sci2, NULL, &imgAvail); vkCreateSem(dev, &sci2, NULL, &renderDone);
    VkFence fence = 0; VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, 1};
    vkCreateFence(dev, &fci, NULL, &fence);

    for (int frame = 0; frame < 180; frame++) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 0;
            TranslateMessage(&msg); DispatchMessageA(&msg);
        }
        vkWaitFences(dev, 1, &fence, 1, UINT64_MAX);
        vkResetFences(dev, 1, &fence);
        uint32_t idx = 0;
        vkAcquireNext(dev, swapchain, UINT64_MAX, imgAvail, 0, &idx);

        VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
        vkBeginCmd(cmdBuf, &cbi);
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier b1{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, 0, imgs[idx], range};
        vkCmdBarrier(cmdBuf, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
        float t = (frame % 60) / 60.0f;
        VkClearColorValue color{{t, 1.0f - t, 0.3f, 1.0f}};
        vkCmdClearColor(cmdBuf, imgs[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
        VkImageMemoryBarrier b2{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, 0,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0, 0, imgs[idx], range};
        vkCmdBarrier(cmdBuf, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b2);
        vkEndCmd(cmdBuf);

        VkFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 1, &imgAvail, &stage, 1, &cmdBuf, 1, &renderDone};
        vkQueueSubmit(queue, 1, &sub, fence);
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, NULL, 1, &renderDone, 1, &swapchain, &idx, NULL};
        r = vkQueuePresent(queue, &pi);
        if (frame == 0) printf("First vkQueuePresentKHR=%d\n", r);
        Sleep(16);
    }
    printf("Vulkan test finished 180 frames cleanly!\n");
    return 0;
}
EOF

"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang++" -O2 "$TEST_DIR/vk_x64_gui.c" -lgdi32 -luser32 -o "$TEST_DIR/vk_x64_gui.exe"
adb push "$TEST_DIR/vk_x64_gui.exe" /sdcard/Download/
adb push "$TEST_DIR/vk_x64_gui.exe" /data/local/tmp/
adb shell chmod 644 /data/local/tmp/vk_x64_gui.exe
echo "=== Built & pushed vk_x64_gui.exe ==="
