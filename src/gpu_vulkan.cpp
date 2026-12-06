// Vulkan backend (Windows and Linux): SDL makes the surface, Skia's Ganesh
// draws into the swapchain images. Frame pacing follows Skia's own
// VulkanWindowContext: one acquire semaphore per frame (Skia deletes it after
// waiting on it) and a render semaphore per backbuffer slot that the present
// waits on.
#ifdef SK_VULKAN

#include "gpu.h"

#include "include/core/SkColorSpace.h"
#include "include/gpu/MutableTextureState.h"
#include "include/gpu/ganesh/GrBackendSemaphore.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/vk/GrVkBackendSemaphore.h"
#include "include/gpu/ganesh/vk/GrVkBackendSurface.h"
#include "include/gpu/ganesh/vk/GrVkDirectContext.h"
#include "include/gpu/ganesh/vk/GrVkTypes.h"
#include "include/gpu/vk/VulkanBackendContext.h"
#include "include/gpu/vk/VulkanExtensions.h"
#include "include/gpu/vk/VulkanMutableTextureState.h"

#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <cstring>
#include <vector>

#ifdef CreateSemaphore // <windows.h> macro
#undef CreateSemaphore
#endif

namespace {

// The handful of Vulkan entry points this file calls itself (Skia loads its
// own through fGetProc). Loaded from SDL's vkGetInstanceProcAddr, so nothing
// links against the Vulkan loader.
struct Vk {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;
    PFN_vkCreateInstance CreateInstance = nullptr;
    PFN_vkEnumerateInstanceVersion EnumerateInstanceVersion = nullptr;
    PFN_vkDestroyInstance DestroyInstance = nullptr;
    PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
    PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;
    PFN_vkGetPhysicalDeviceFeatures GetPhysicalDeviceFeatures = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties = nullptr;
    PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceSupportKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR GetPhysicalDeviceSurfaceFormatsKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR GetPhysicalDeviceSurfacePresentModesKHR = nullptr;
    PFN_vkDestroySurfaceKHR DestroySurfaceKHR = nullptr;
    PFN_vkCreateDevice CreateDevice = nullptr;
    // Device level
    PFN_vkDestroyDevice DestroyDevice = nullptr;
    PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
    PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
    PFN_vkQueueWaitIdle QueueWaitIdle = nullptr;
    PFN_vkCreateSemaphore CreateSemaphore = nullptr;
    PFN_vkDestroySemaphore DestroySemaphore = nullptr;
    PFN_vkCreateSwapchainKHR CreateSwapchainKHR = nullptr;
    PFN_vkDestroySwapchainKHR DestroySwapchainKHR = nullptr;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR = nullptr;
    PFN_vkAcquireNextImageKHR AcquireNextImageKHR = nullptr;
    PFN_vkQueuePresentKHR QueuePresentKHR = nullptr;
};

#define VK_LOAD_INSTANCE(fn) vk.fn = reinterpret_cast<PFN_vk##fn>(vk.GetInstanceProcAddr(instance_, "vk" #fn))
#define VK_LOAD_DEVICE(fn) vk.fn = reinterpret_cast<PFN_vk##fn>(vk.GetDeviceProcAddr(device_, "vk" #fn))

class VulkanGpu final : public Gpu {
public:
    VulkanGpu(SDL_Window* window, bool vsync) : window_(window), vsync_(vsync) {}

    ~VulkanGpu() override {
        if (device_ && vk.DeviceWaitIdle) vk.DeviceWaitIdle(device_);
        destroySwapchain(VK_NULL_HANDLE);
        if (ctx_) {
            ctx_->abandonContext();
            ctx_.reset();
        }
        if (device_) vk.DestroyDevice(device_, nullptr);
        if (surface_) vk.DestroySurfaceKHR(instance_, surface_, nullptr);
        if (instance_) vk.DestroyInstance(instance_, nullptr);
    }

    bool init() {
        vk.GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
        if (!vk.GetInstanceProcAddr) return fail("no Vulkan loader");
        VK_LOAD_INSTANCE(CreateInstance);
        VK_LOAD_INSTANCE(EnumerateInstanceVersion);
        if (!vk.CreateInstance) return fail("vkCreateInstance missing");

        uint32_t apiVersion = VK_API_VERSION_1_0;
        if (vk.EnumerateInstanceVersion) vk.EnumerateInstanceVersion(&apiVersion);
        if (apiVersion < VK_API_VERSION_1_1) return fail("Vulkan 1.1 is required");
        apiVersion = std::min<uint32_t>(apiVersion, VK_API_VERSION_1_3);

        Uint32 sdlExtCount = 0;
        const char* const* sdlExts = SDL_Vulkan_GetInstanceExtensions(&sdlExtCount);
        if (!sdlExts) return fail("no surface extensions");
        instanceExts_.assign(sdlExts, sdlExts + sdlExtCount);

        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "PearLyrics";
        app.apiVersion = apiVersion;
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &app;
        ici.enabledExtensionCount = static_cast<uint32_t>(instanceExts_.size());
        ici.ppEnabledExtensionNames = instanceExts_.data();
        if (vk.CreateInstance(&ici, nullptr, &instance_) != VK_SUCCESS) return fail("vkCreateInstance failed");
        apiVersion_ = apiVersion;

        VK_LOAD_INSTANCE(GetDeviceProcAddr);
        VK_LOAD_INSTANCE(DestroyInstance);
        VK_LOAD_INSTANCE(EnumeratePhysicalDevices);
        VK_LOAD_INSTANCE(GetPhysicalDeviceProperties);
        VK_LOAD_INSTANCE(GetPhysicalDeviceFeatures);
        VK_LOAD_INSTANCE(GetPhysicalDeviceQueueFamilyProperties);
        VK_LOAD_INSTANCE(EnumerateDeviceExtensionProperties);
        VK_LOAD_INSTANCE(GetPhysicalDeviceSurfaceSupportKHR);
        VK_LOAD_INSTANCE(GetPhysicalDeviceSurfaceCapabilitiesKHR);
        VK_LOAD_INSTANCE(GetPhysicalDeviceSurfaceFormatsKHR);
        VK_LOAD_INSTANCE(GetPhysicalDeviceSurfacePresentModesKHR);
        VK_LOAD_INSTANCE(DestroySurfaceKHR);
        VK_LOAD_INSTANCE(CreateDevice);

        if (!SDL_Vulkan_CreateSurface(window_, instance_, nullptr, &surface_)) return fail(SDL_GetError());
        if (!pickDevice()) return fail("no Vulkan GPU can present to this window");
        if (!createDevice()) return fail("vkCreateDevice failed");

        skgpu::VulkanBackendContext be;
        be.fInstance = instance_;
        be.fPhysicalDevice = phys_;
        be.fDevice = device_;
        be.fQueue = queue_;
        be.fGraphicsQueueIndex = queueFamily_;
        be.fMaxAPIVersion = apiVersion_;
        PFN_vkGetInstanceProcAddr gipa = vk.GetInstanceProcAddr;
        PFN_vkGetDeviceProcAddr gdpa = vk.GetDeviceProcAddr;
        be.fGetProc = [gipa, gdpa](const char* name, VkInstance instance, VkDevice device) -> PFN_vkVoidFunction {
            if (device != VK_NULL_HANDLE) return gdpa(device, name);
            return gipa(instance, name);
        };
        extensions_.init(be.fGetProc, instance_, phys_, static_cast<uint32_t>(instanceExts_.size()),
                         instanceExts_.data(), static_cast<uint32_t>(deviceExts_.size()), deviceExts_.data());
        be.fVkExtensions = &extensions_;
        be.fDeviceFeatures = &features_;
        ctx_ = GrDirectContexts::MakeVulkan(be);
        if (!ctx_) return fail("Skia could not start on Vulkan");
        return true;
    }

    SkCanvas* beginFrame(int pw, int ph) override {
        if (pw <= 0 || ph <= 0) return nullptr;
        if (!swapchain_ || pw != width_ || ph != height_ || needRecreate_) {
            if (!createSwapchain(pw, ph)) return nullptr;
        }
        current_ = (current_ + 1) % static_cast<int>(backbuffers_.size());

        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore acquired = VK_NULL_HANDLE;
        if (vk.CreateSemaphore(device_, &sci, nullptr, &acquired) != VK_SUCCESS) return nullptr;
        VkResult r = vk.AcquireNextImageKHR(device_, swapchain_, UINT64_MAX, acquired, VK_NULL_HANDLE, &imageIndex_);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_ERROR_SURFACE_LOST_KHR) {
            vk.DestroySemaphore(device_, acquired, nullptr);
            needRecreate_ = true;
            return nullptr;
        }
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
            vk.DestroySemaphore(device_, acquired, nullptr);
            return nullptr;
        }
        if (r == VK_SUBOPTIMAL_KHR) needRecreate_ = true;

        SkSurface* surface = surfaces_[imageIndex_].get();
        GrBackendSemaphore wait = GrBackendSemaphores::MakeVk(acquired);
        surface->wait(1, &wait); // Skia deletes the semaphore once it has waited
        return surface->getCanvas();
    }

    void endFrame() override {
        SkSurface* surface = surfaces_[imageIndex_].get();
        VkSemaphore rendered = backbuffers_[static_cast<size_t>(current_)];
        GrBackendSemaphore signal = GrBackendSemaphores::MakeVk(rendered);
        GrFlushInfo info;
        info.fNumSemaphores = 1;
        info.fSignalSemaphores = &signal;
        skgpu::MutableTextureState present =
            skgpu::MutableTextureStates::MakeVulkan(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, queueFamily_);
        ctx_->flush(surface, info, &present);
        ctx_->submit();

        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &rendered;
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain_;
        pi.pImageIndices = &imageIndex_;
        VkResult r = vk.QueuePresentKHR(queue_, &pi);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) needRecreate_ = true;
    }

    GpuApi api() const override { return GpuApi::Vulkan; }

private:
    bool fail(const char* why) {
        SDL_Log("Vulkan unavailable: %s", why);
        return false;
    }

    bool pickDevice() {
        uint32_t n = 0;
        vk.EnumeratePhysicalDevices(instance_, &n, nullptr);
        std::vector<VkPhysicalDevice> devices(n);
        if (n) vk.EnumeratePhysicalDevices(instance_, &n, devices.data());
        int bestScore = -1;
        for (VkPhysicalDevice d : devices) {
            VkPhysicalDeviceProperties props;
            vk.GetPhysicalDeviceProperties(d, &props);
            if (props.apiVersion < VK_API_VERSION_1_1) continue;
            if (!hasDeviceExtension(d, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
            uint32_t qn = 0;
            vk.GetPhysicalDeviceQueueFamilyProperties(d, &qn, nullptr);
            std::vector<VkQueueFamilyProperties> qs(qn);
            vk.GetPhysicalDeviceQueueFamilyProperties(d, &qn, qs.data());
            for (uint32_t i = 0; i < qn; i++) {
                VkBool32 present = VK_FALSE;
                vk.GetPhysicalDeviceSurfaceSupportKHR(d, i, surface_, &present);
                if (!(qs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !present) continue;
                // A discrete GPU first, then integrated, then anything else.
                int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                            : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                                                                                         : 1;
                if (score > bestScore) {
                    bestScore = score;
                    phys_ = d;
                    queueFamily_ = i;
                    apiVersion_ = std::min(apiVersion_, props.apiVersion);
                }
                break;
            }
        }
        return bestScore >= 0;
    }

    bool hasDeviceExtension(VkPhysicalDevice d, const char* name) {
        uint32_t n = 0;
        vk.EnumerateDeviceExtensionProperties(d, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> exts(n);
        if (n) vk.EnumerateDeviceExtensionProperties(d, nullptr, &n, exts.data());
        for (auto& e : exts)
            if (std::strcmp(e.extensionName, name) == 0) return true;
        return false;
    }

    bool createDevice() {
        deviceExts_ = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        float priority = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = queueFamily_;
        qci.queueCount = 1;
        qci.pQueuePriorities = &priority;
        // No optional features: Skia only needs core Vulkan 1.1 for this app.
        features_ = VkPhysicalDeviceFeatures{};
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = static_cast<uint32_t>(deviceExts_.size());
        dci.ppEnabledExtensionNames = deviceExts_.data();
        dci.pEnabledFeatures = &features_;
        if (vk.CreateDevice(phys_, &dci, nullptr, &device_) != VK_SUCCESS) return false;
        VK_LOAD_DEVICE(DestroyDevice);
        VK_LOAD_DEVICE(GetDeviceQueue);
        VK_LOAD_DEVICE(DeviceWaitIdle);
        VK_LOAD_DEVICE(QueueWaitIdle);
        VK_LOAD_DEVICE(CreateSemaphore);
        VK_LOAD_DEVICE(DestroySemaphore);
        VK_LOAD_DEVICE(CreateSwapchainKHR);
        VK_LOAD_DEVICE(DestroySwapchainKHR);
        VK_LOAD_DEVICE(GetSwapchainImagesKHR);
        VK_LOAD_DEVICE(AcquireNextImageKHR);
        VK_LOAD_DEVICE(QueuePresentKHR);
        vk.GetDeviceQueue(device_, queueFamily_, 0, &queue_);
        return queue_ != VK_NULL_HANDLE;
    }

    bool createSwapchain(int pw, int ph) {
        needRecreate_ = false;
        VkSurfaceCapabilitiesKHR caps;
        if (vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &caps) != VK_SUCCESS) return false;

        uint32_t fn = 0;
        vk.GetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fn, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(fn);
        if (fn) vk.GetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fn, formats.data());
        // 8-bit UNORM, like the GL and Metal paths (Skia does the sRGB math).
        VkSurfaceFormatKHR chosen{VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        for (auto& f : formats) {
            if (f.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) continue;
            if (f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) {
                chosen = f;
                break;
            }
        }
        if (chosen.format == VK_FORMAT_UNDEFINED) return fail("no 8-bit swapchain format");
        SkColorType colorType =
            chosen.format == VK_FORMAT_B8G8R8A8_UNORM ? kBGRA_8888_SkColorType : kRGBA_8888_SkColorType;

        uint32_t pn = 0;
        vk.GetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &pn, nullptr);
        std::vector<VkPresentModeKHR> modes(pn);
        if (pn) vk.GetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &pn, modes.data());
        auto has = [&](VkPresentModeKHR m) { return std::find(modes.begin(), modes.end(), m) != modes.end(); };
        // VSync on: FIFO (always there). Off: immediate, else mailbox.
        VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
        if (!vsync_) {
            if (has(VK_PRESENT_MODE_IMMEDIATE_KHR)) mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
            else if (has(VK_PRESENT_MODE_MAILBOX_KHR)) mode = VK_PRESENT_MODE_MAILBOX_KHR;
        }

        VkExtent2D extent{static_cast<uint32_t>(pw), static_cast<uint32_t>(ph)};
        if (caps.currentExtent.width != UINT32_MAX) extent = caps.currentExtent;
        extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
        if (extent.width == 0 || extent.height == 0) return false;

        uint32_t imageCount = std::max<uint32_t>(caps.minImageCount, 2) + 1;
        if (caps.maxImageCount) imageCount = std::min(imageCount, caps.maxImageCount);

        VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (caps.supportedUsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT) usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
        if (caps.supportedUsageFlags & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)
            usage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
        usage &= caps.supportedUsageFlags;

        VkCompositeAlphaFlagBitsKHR alpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                                                ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                                : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;

        VkSwapchainKHR old = swapchain_;
        VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        sci.surface = surface_;
        sci.minImageCount = imageCount;
        sci.imageFormat = chosen.format;
        sci.imageColorSpace = chosen.colorSpace;
        sci.imageExtent = extent;
        sci.imageArrayLayers = 1;
        sci.imageUsage = usage;
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                               ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                               : caps.currentTransform;
        sci.compositeAlpha = alpha;
        sci.presentMode = mode;
        sci.clipped = VK_TRUE;
        sci.oldSwapchain = old;

        if (device_) vk.DeviceWaitIdle(device_);
        VkSwapchainKHR created = VK_NULL_HANDLE;
        if (vk.CreateSwapchainKHR(device_, &sci, nullptr, &created) != VK_SUCCESS) return fail("swapchain failed");
        destroySwapchain(old);
        swapchain_ = created;
        width_ = pw;
        height_ = ph;

        uint32_t n = 0;
        vk.GetSwapchainImagesKHR(device_, swapchain_, &n, nullptr);
        std::vector<VkImage> images(n);
        vk.GetSwapchainImagesKHR(device_, swapchain_, &n, images.data());
        surfaces_.clear();
        for (VkImage img : images) {
            GrVkImageInfo info;
            info.fImage = img;
            info.fImageTiling = VK_IMAGE_TILING_OPTIMAL;
            info.fImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            info.fFormat = chosen.format;
            info.fImageUsageFlags = usage;
            info.fLevelCount = 1;
            info.fCurrentQueueFamily = queueFamily_;
            info.fSharingMode = VK_SHARING_MODE_EXCLUSIVE;
            auto rt = GrBackendRenderTargets::MakeVk(static_cast<int>(extent.width),
                                                     static_cast<int>(extent.height), info);
            SkSurfaceProps props;
            surfaces_.push_back(SkSurfaces::WrapBackendRenderTarget(ctx_.get(), rt, kTopLeft_GrSurfaceOrigin,
                                                                   colorType, SkColorSpace::MakeSRGB(), &props));
            if (!surfaces_.back()) return fail("Skia could not wrap a swapchain image");
        }

        // One render semaphore per slot; one more slot than images so a
        // slot is never reused while its present may still be waiting.
        VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        backbuffers_.assign(n + 1, VK_NULL_HANDLE);
        for (auto& s : backbuffers_)
            if (vk.CreateSemaphore(device_, &semInfo, nullptr, &s) != VK_SUCCESS) return fail("semaphore failed");
        current_ = 0;
        return true;
    }

    // Frees the surfaces and semaphores of the current swapchain, and the
    // swapchain `old` (which a new one may have just replaced).
    void destroySwapchain(VkSwapchainKHR old) {
        if (!device_) return;
        if (ctx_) ctx_->flushAndSubmit(GrSyncCpu::kYes);
        if (vk.QueueWaitIdle && queue_) vk.QueueWaitIdle(queue_);
        surfaces_.clear();
        for (VkSemaphore s : backbuffers_)
            if (s) vk.DestroySemaphore(device_, s, nullptr);
        backbuffers_.clear();
        if (old) vk.DestroySwapchainKHR(device_, old, nullptr);
        if (old == swapchain_) swapchain_ = VK_NULL_HANDLE;
    }

    Vk vk;
    SDL_Window* window_;
    bool vsync_;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queueFamily_ = 0;
    uint32_t apiVersion_ = VK_API_VERSION_1_1;
    std::vector<const char*> instanceExts_;
    std::vector<const char*> deviceExts_;
    VkPhysicalDeviceFeatures features_{};
    skgpu::VulkanExtensions extensions_;
    sk_sp<GrDirectContext> ctx_;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<sk_sp<SkSurface>> surfaces_;
    std::vector<VkSemaphore> backbuffers_;
    int current_ = 0;
    uint32_t imageIndex_ = 0;
    int width_ = 0, height_ = 0;
    bool needRecreate_ = false;
};

} // namespace

std::unique_ptr<Gpu> makeVulkanGpu(SDL_Window* window, bool vsync) {
    auto g = std::make_unique<VulkanGpu>(window, vsync);
    if (!g->init()) return nullptr;
    return g;
}

#endif // SK_VULKAN
