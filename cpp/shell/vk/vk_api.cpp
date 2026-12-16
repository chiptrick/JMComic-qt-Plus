#include "vk_api.h"

#include <QLibrary>
#include <QRecursiveMutex>
#include <QVector>

#include <cstring>
#include <type_traits>

namespace vk {
namespace {

Api g_api;

// g_api 同时被主线程（页面 GPU 枚举）与 QtConcurrent 工作线程（测速硬件清单）调用；
// instance 级函数指针的解析/重置/枚举必须串行化，否则并发调用会互相改写悬空指针。
QRecursiveMutex &ApiMutex()
{
    static QRecursiveMutex m;
    return m;
}

#ifdef Q_OS_ANDROID
const char *kLoaderName = "libvulkan.so";
#else
const char *kLoaderName = "vulkan-1";
#endif

template <typename T>
bool Resolve(T *slot, PFN_vkGetInstanceProcAddr getProc, VkInstance inst, const char *name,
             QString *missing)
{
    if (*slot)
        return true;
    auto fn = getProc(inst, name);
    if (!fn) {
        if (missing && !missing->contains(QString::fromLatin1(name)))
            *missing += QString::fromLatin1(name) + QLatin1Char(' ');
        return false;
    }
    *slot = reinterpret_cast<T>(fn);
    return true;
}

}  // namespace

Api &Get()
{
    return g_api;
}

QString ResultText(VkResult r)
{
    switch (r) {
    case VK_SUCCESS:
        return QStringLiteral("VK_SUCCESS");
    case VK_NOT_READY:
        return QStringLiteral("VK_NOT_READY");
    case VK_TIMEOUT:
        return QStringLiteral("VK_TIMEOUT");
    case VK_INCOMPLETE:
        return QStringLiteral("VK_INCOMPLETE");
    case VK_ERROR_OUT_OF_HOST_MEMORY:
        return QStringLiteral("VK_ERROR_OUT_OF_HOST_MEMORY");
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        return QStringLiteral("VK_ERROR_OUT_OF_DEVICE_MEMORY");
    case VK_ERROR_INITIALIZATION_FAILED:
        return QStringLiteral("VK_ERROR_INITIALIZATION_FAILED");
    case VK_ERROR_DEVICE_LOST:
        return QStringLiteral("VK_ERROR_DEVICE_LOST");
    case VK_ERROR_MEMORY_MAP_FAILED:
        return QStringLiteral("VK_ERROR_MEMORY_MAP_FAILED");
    case VK_ERROR_LAYER_NOT_PRESENT:
        return QStringLiteral("VK_ERROR_LAYER_NOT_PRESENT");
    case VK_ERROR_EXTENSION_NOT_PRESENT:
        return QStringLiteral("VK_ERROR_EXTENSION_NOT_PRESENT");
    case VK_ERROR_FEATURE_NOT_PRESENT:
        return QStringLiteral("VK_ERROR_FEATURE_NOT_PRESENT");
    case VK_ERROR_INCOMPATIBLE_DRIVER:
        return QStringLiteral("VK_ERROR_INCOMPATIBLE_DRIVER");
    case VK_ERROR_TOO_MANY_OBJECTS:
        return QStringLiteral("VK_ERROR_TOO_MANY_OBJECTS");
    case VK_ERROR_FORMAT_NOT_SUPPORTED:
        return QStringLiteral("VK_ERROR_FORMAT_NOT_SUPPORTED");
    case VK_ERROR_FRAGMENTED_POOL:
        return QStringLiteral("VK_ERROR_FRAGMENTED_POOL");
    case VK_ERROR_OUT_OF_POOL_MEMORY:
        return QStringLiteral("VK_ERROR_OUT_OF_POOL_MEMORY");
    default:
        return QStringLiteral("VkResult(%1)").arg(int(r));
    }
}

bool Load()
{
    QMutexLocker<QRecursiveMutex> lock(&ApiMutex());
    Api &a = g_api;
    if (a.loaded)
        return true;
    if (!a.error.isEmpty())
        return false;

    // 必须是 static 且禁止卸载：QLibrary 析构会 dlclose，函数指针立刻变悬空
    // （第一次实测就是"解析全部成功、调用即段错误"）。
    static QLibrary lib;
    lib.setFileName(QString::fromLatin1(kLoaderName));
    lib.setLoadHints(QLibrary::PreventUnloadHint);
    if (!lib.load()) {
        a.error = QStringLiteral("缺少 Vulkan loader（%1）：%2")
                      .arg(QString::fromLatin1(kLoaderName), lib.errorString());
        return false;
    }
    a.loaderPath = lib.fileName();

    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(lib.resolve("vkGetInstanceProcAddr"));
    if (!gipa) {
        a.error = QStringLiteral("Vulkan loader 缺少 vkGetInstanceProcAddr（%1）").arg(lib.fileName());
        return false;
    }
    a.GetInstanceProcAddr = gipa;

    // instance 之前只能拿到这三个（Windows loader 的 vkGetInstanceProcAddr 在
    // instance=null 时对其余名字一律返回 null，这不是缺函数，是调用时机不对）
    QString missing;
    Resolve(&a.EnumerateInstanceVersion, gipa, nullptr, "vkEnumerateInstanceVersion", &missing);
    Resolve(&a.CreateInstance, gipa, nullptr, "vkCreateInstance", &missing);
    if (!a.CreateInstance) {
        a.error = QStringLiteral("Vulkan loader 缺少必需入口：%1").arg(missing.trimmed());
        return false;
    }
    a.loaded = true;
    return true;
}

bool ResolveInstance(VkInstance inst)
{
    QMutexLocker<QRecursiveMutex> lock(&ApiMutex());
    Api &a = g_api;
    if (!a.loaded || inst == VK_NULL_HANDLE) {
        a.error = QStringLiteral("ResolveInstance 需要已加载的 loader 与有效 instance");
        return false;
    }
    QString missing;
    auto gipa = a.GetInstanceProcAddr;
    // 这里必须**无条件重新解析**：instance 级入口是按 instance 解析的，上一个
    // instance（EnumerateDevices 的临时实例 / 上一次 Shutdown 的实例）销毁后，
    // 旧指针就是悬空的。Resolve() 遇到非空槽位会直接返回成功，所以不能复用它。
    auto R = [&](auto &slot, const char *name) {
        slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(gipa(inst, name));
        if (!slot && !missing.contains(QString::fromLatin1(name)))
            missing += QString::fromLatin1(name) + QLatin1Char(' ');
        return slot != nullptr;
    };
    R(a.DestroyInstance, "vkDestroyInstance");
    R(a.GetDeviceProcAddr, "vkGetDeviceProcAddr");
    R(a.EnumeratePhysicalDevices, "vkEnumeratePhysicalDevices");
    R(a.GetPhysicalDeviceProperties, "vkGetPhysicalDeviceProperties");
    R(a.GetPhysicalDeviceFeatures, "vkGetPhysicalDeviceFeatures");
    R(a.GetPhysicalDeviceMemoryProperties, "vkGetPhysicalDeviceMemoryProperties");
    R(a.GetPhysicalDeviceQueueFamilyProperties, "vkGetPhysicalDeviceQueueFamilyProperties");
    R(a.CreateDevice, "vkCreateDevice");
    // 1.1+ 入口可选：解析不到只是能力降级（fp16 / push descriptor 关闭）
    R(a.EnumerateDeviceExtensionProperties, "vkEnumerateDeviceExtensionProperties");
    if (!R(a.GetPhysicalDeviceFeatures2, "vkGetPhysicalDeviceFeatures2"))
        R(a.GetPhysicalDeviceFeatures2, "vkGetPhysicalDeviceFeatures2KHR");
    if (!a.EnumeratePhysicalDevices || !a.CreateDevice || !a.GetDeviceProcAddr) {
        a.error = QStringLiteral("instance 级入口缺失：%1").arg(missing.trimmed());
        return false;
    }
    return true;
}

void ResetInstanceEntries()
{
    QMutexLocker<QRecursiveMutex> lock(&ApiMutex());
    Api &a = g_api;
    a.DestroyInstance = nullptr;
    a.GetDeviceProcAddr = nullptr;
    a.EnumeratePhysicalDevices = nullptr;
    a.GetPhysicalDeviceProperties = nullptr;
    a.GetPhysicalDeviceFeatures = nullptr;
    a.GetPhysicalDeviceMemoryProperties = nullptr;
    a.GetPhysicalDeviceQueueFamilyProperties = nullptr;
    a.CreateDevice = nullptr;
    a.EnumerateDeviceExtensionProperties = nullptr;
    a.GetPhysicalDeviceFeatures2 = nullptr;
}

bool EnumerateDevices(QList<DeviceInfo> *out, QString *error)
{
    // 并发安全：本函数只使用局部解析出的函数指针（临时 instance），绝不写全局
    // g_api 的 instance 级入口——主线程打开 SR 页与测速工作线程会同时枚举设备，
    // 旧实现用 ResolveInstance/ResetInstanceEntries 并发改写 g_api 会偶发访问违例。
    QMutexLocker<QRecursiveMutex> lock(&ApiMutex());
    if (!Load()) {
        if (error)
            *error = g_api.error;
        return false;
    }
    const PFN_vkGetInstanceProcAddr gipa = g_api.GetInstanceProcAddr;
    if (!gipa) {
        if (error)
            *error = QStringLiteral("Vulkan loader 缺少 vkGetInstanceProcAddr");
        return false;
    }
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "jmcomic-vk-probe";
    app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app;
    VkInstance inst = VK_NULL_HANDLE;
    VkResult r = g_api.CreateInstance(&ci, nullptr, &inst);
    if (r != VK_SUCCESS) {
        if (error)
            *error = QStringLiteral("vkCreateInstance 失败：%1").arg(ResultText(r));
        return false;
    }
    auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(gipa(inst, "vkDestroyInstance"));
    auto enumPhys = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
        gipa(inst, "vkEnumeratePhysicalDevices"));
    auto getProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        gipa(inst, "vkGetPhysicalDeviceProperties"));
    auto getMem = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(inst, "vkGetPhysicalDeviceMemoryProperties"));
    if (!enumPhys || !getProps || !getMem) {
        if (destroy)
            destroy(inst, nullptr);
        if (error)
            *error = QStringLiteral("instance 级入口缺失：vkEnumeratePhysicalDevices/"
                                    "vkGetPhysicalDeviceProperties/vkGetPhysicalDeviceMemoryProperties");
        return false;
    }
    quint32 count = 0;
    enumPhys(inst, &count, nullptr);
    QVector<VkPhysicalDevice> devs(static_cast<int>(count));
    if (count > 0)
        enumPhys(inst, &count, devs.data());

    for (quint32 i = 0; i < count; ++i) {
        VkPhysicalDeviceProperties p{};
        getProps(devs[int(i)], &p);
        DeviceInfo info;
        info.name = QString::fromUtf8(p.deviceName);
        info.vendorId = p.vendorID;
        info.deviceId = p.deviceID;
        info.type = p.deviceType;
        info.apiVersion = p.apiVersion;
        info.driverVersion = p.driverVersion;
        info.maxWorkGroupInvocations = p.limits.maxComputeWorkGroupInvocations;
        info.maxWorkGroupSize[0] = p.limits.maxComputeWorkGroupSize[0];
        info.maxWorkGroupSize[1] = p.limits.maxComputeWorkGroupSize[1];
        info.maxWorkGroupSize[2] = p.limits.maxComputeWorkGroupSize[2];
        info.maxStorageBufferRange = p.limits.maxStorageBufferRange;
        info.maxComputeSharedMemory = p.limits.maxComputeSharedMemorySize;

        VkPhysicalDeviceMemoryProperties mp{};
        getMem(devs[int(i)], &mp);
        for (quint32 h = 0; h < mp.memoryHeapCount; ++h) {
            if (mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                info.vramBytes = qMax(info.vramBytes, quint64(mp.memoryHeaps[h].size));
        }
        if (out)
            out->append(info);
    }
    if (destroy)
        destroy(inst, nullptr);
    if (count == 0) {
        if (error)
            *error = QStringLiteral("没有可用 Vulkan 物理设备（驱动/显卡不支持）");
        return false;
    }
    return true;
}

QString DeviceInfo::typeName() const
{
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        return QStringLiteral("igpu");
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        return QStringLiteral("dgpu");
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        return QStringLiteral("vgpu");
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        return QStringLiteral("cpu");
    default:
        return QStringLiteral("other");
    }
}

QString DeviceInfo::summary() const
{
    return QStringLiteral("name=%1 type=%2 api=%3.%4.%5 vramMB=%6 wgInvoc=%7 sbRangeMB=%8 shmemKB=%9")
        .arg(name, typeName())
        .arg(VK_VERSION_MAJOR(apiVersion))
        .arg(VK_VERSION_MINOR(apiVersion))
        .arg(VK_VERSION_PATCH(apiVersion))
        .arg(vramBytes / (1024 * 1024))
        .arg(maxWorkGroupInvocations)
        .arg(maxStorageBufferRange / (1024 * 1024))
        .arg(maxComputeSharedMemory / 1024);
}

}  // namespace vk
