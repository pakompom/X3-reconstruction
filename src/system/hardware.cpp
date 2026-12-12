#include "settings.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <oleauto.h>
#include <initguid.h>
#include <algorithm>
#include <cstdlib>
#include <dxdiag.h>

namespace x3::system {
namespace {
template <class T> struct ComRef {
    T* value{};

    ~ComRef() {
        if (value) {
            value->Release();
        }
    }

    ComRef() = default;
    ComRef(const ComRef&) = delete;

    ComRef(ComRef&& other) noexcept : value(other.value) {
        other.value = nullptr;
    }

    T* operator->() const {
        return value;
    }
};

// DxDiag_InitProvider, DxDiag_ReleaseProvider. Windows 0x004d4c50, 0x004d4cd0
struct DxDiag {
    struct Apartment {
        bool initialized = SUCCEEDED(CoInitialize(nullptr));

        ~Apartment() {
            if (initialized) {
                CoUninitialize();
            }
        }
    } apartment;

    ComRef<IDxDiagProvider> provider;
    ComRef<IDxDiagContainer> root;

    DxDiag() {
        if (FAILED(CoCreateInstance(CLSID_DxDiagProvider, nullptr, CLSCTX_INPROC_SERVER, IID_IDxDiagProvider,
                                    reinterpret_cast<void**>(&provider.value)))) {
            return;
        }
        DXDIAG_INIT_PARAMS params{sizeof(params), DXDIAG_DX9_SDK_VERSION, FALSE, nullptr};
        if (SUCCEEDED(provider->Initialize(&params))) {
            provider->GetRootContainer(&root.value);
        }
    }
};

// DxDiag_GetChildContainer. Windows 0x004d57a0
ComRef<IDxDiagContainer> child(IDxDiagContainer* parent, const wchar_t* name) {
    ComRef<IDxDiagContainer> result;
    if (parent) {
        parent->GetChildContainer(name, &result.value);
    }
    return result;
}

// DxDiag_GetStringProperty. Windows 0x004d58c0
std::string property(IDxDiagContainer* node, const wchar_t* name) {
    VARIANT value;
    VariantInit(&value);
    if (!node || FAILED(node->GetProp(name, &value))) {
        return {};
    }
    std::string result;
    if (value.vt == VT_BSTR) {
        int length = SysStringLen(value.bstrVal);
        int size = WideCharToMultiByte(CP_UTF8, 0, value.bstrVal, length, nullptr, 0, nullptr, nullptr);
        result.resize(size);
        if (size) {
            WideCharToMultiByte(CP_UTF8, 0, value.bstrVal, length, result.data(), size, nullptr, nullptr);
        }
    } else {
        result = std::to_string(value.iVal);
    }
    VariantClear(&value);
    return result;
}

int decimalProperty(IDxDiagContainer* node, const wchar_t* name) {
    auto text = property(node, name);
    return text.empty() ? -1 : std::atoi(text.c_str());
}
}

// S_ResetVideoDefaults, DxDiag_GetDisplayMemoryMB. Windows 0x004d7570, 0x004d4d30
void SystemState::S_ResetVideoDefaultsFromHardware() {
    DxDiag dx;
    auto displays = child(dx.root.value, L"DxDiag_DisplayDevices");
    int memory = 0;
    for (int i = 0; i < 3; ++i) {
        auto display = child(displays.value, std::to_wstring(i).c_str());
        memory = std::max(memory, decimalProperty(display.value, L"szDisplayMemoryLocalized"));
    }
    adapterName.clear();
    adapterOrdinal = -1;
    videoMode = 0;
    S_ResetVideoDefaults(GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), memory);
}

// Physical memory, CPU description, DirectX and OS queries. Windows 0x004d5120,
// 0x004d5440, 0x004d5560, 0x004d5680. Display description and driver 0x004d4e80, 0x004d4fd0.
void SystemState::S_SetHardwareRequirements() {
    // ORIGINAL_DEVIATION: Retail Windows aborts startup if DxDiag is unavailable.
    // Keep hardware descriptions optional and fall back to the system RAM query.
    DxDiag dx;
    auto system = child(dx.root.value, L"DxDiag_SystemInfo");
    const int ram = decimalProperty(system.value, L"szPhysicalMemoryEnglish");
    if (ram > 0) {
        usableRamMB = static_cast<unsigned>(ram);
    } else {
        MEMORYSTATUSEX status{};
        status.dwLength = sizeof(status);
        if (GlobalMemoryStatusEx(&status)) {
            usableRamMB = static_cast<unsigned>(status.ullTotalPhys >> 20);
        }
    }
    if (!dx.root.value) {
        return;
    }
    cpuName = property(system.value, L"szProcessorEnglish");
    osDescription = property(system.value, L"szOSExLongEnglish");
    graphicsApi = property(system.value, L"szDirectXVersionLongEnglish");
    auto displays = child(dx.root.value, L"DxDiag_DisplayDevices");
    auto display = child(displays.value, std::to_wstring(std::max(0, adapterOrdinal)).c_str());
    memoryMB = decimalProperty(display.value, L"szDisplayMemoryLocalized");
    graphicsCard = property(display.value, L"szDescription") + " [" + std::to_string(memoryMB) +
                   " MB]    Driver: " + property(display.value, L"szDriverVersion");
}
} // namespace x3::system

#else
namespace x3::system {
void SystemState::S_ResetVideoDefaultsFromHardware() {
    S_ResetVideoDefaults();
}

// S_SetHardwareRequirements, S_ApplyDefault3DSettings, S_SetDefault3DSettings.
// Linux 0x0815fca0, 0x08199870, 0x08199720
void SystemState::S_SetHardwareRequirements() {
    // ORIGINAL_BEHAVIOR: [port] Linux uses fixed hardware figures and render flags. Windows queries the hardware.
    usableRamMB = 1024;
    memoryMB = 128;
    renderFlags |= 0x10280000;
}
} // namespace x3::system
#endif
