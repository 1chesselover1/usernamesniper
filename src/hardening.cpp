// C++20 hardening.cpp ICE (Windows x64) - anti-debug, anti-VM, environment probe
#include "hardening.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>
#include <intrin.h>
#include <iphlpapi.h>
#endif

namespace ice::harden {

namespace {

#ifdef _WIN32

using NtQueryInformationProcessFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

bool peb_debugged() {
    const BYTE* peb = reinterpret_cast<const BYTE*>(__readgsqword(0x60));
    if (!peb) return false;
    return peb[2] != 0; // BeingDebugged
}

bool peb_heap_flags() {
    const BYTE* peb = reinterpret_cast<const BYTE*>(__readgsqword(0x60));
    if (!peb) return false;
    // ProcessHeap is a 64-bit pointer at PEB+0x30 on x64.
    const ULONG_PTR heap = *reinterpret_cast<const ULONG_PTR*>(peb + 0x30);
    if (!heap) return false;
    const DWORD flags = *reinterpret_cast<const DWORD*>(heap + 0x70);
    const DWORD force = *reinterpret_cast<const DWORD*>(heap + 0x74);
    return flags != 2 || force != 0;
}

bool nt_query_debugged() {
    const HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (!ntdll) return false;
    auto fn = reinterpret_cast<NtQueryInformationProcessFn>(
        GetProcAddress(ntdll, "NtQueryInformationProcess"));
    if (!fn) return false;

    DWORD_PTR debug_port = 0;
    if (fn(GetCurrentProcess(), 7 /*ProcessDebugPort*/, &debug_port, sizeof(debug_port), nullptr) == 0 &&
        debug_port != 0) {
        return true;
    }
    DWORD debug_flags = 0;
    if (fn(GetCurrentProcess(), 0x1F /*ProcessDebugFlags*/, &debug_flags, sizeof(debug_flags), nullptr) == 0 &&
        debug_flags == 0) {
        return true; // 0 means "being debugged", 1 means no debugger
    }
    HANDLE debug_obj = nullptr;
    if (fn(GetCurrentProcess(), 0x1E /*ProcessDebugObjectHandle*/, &debug_obj, sizeof(debug_obj), nullptr) == 0 &&
        debug_obj != nullptr) {
        CloseHandle(debug_obj);
        return true;
    }
    return false;
}

bool debugger_present() {
    if (IsDebuggerPresent()) return true;
    BOOL remote = FALSE;
    if (CheckRemoteDebuggerPresent(GetCurrentProcess(), &remote) && remote) return true;
    if (peb_debugged()) return true;
    if (peb_heap_flags()) return true;
    if (nt_query_debugged()) return true;
    return false;
}

bool cpuid_hypervisor() {
    int info[4] = {};
    __cpuid(info, 1);
    return (info[2] & (1 << 31)) != 0; // ECX bit 31
}

bool registry_vm() {
    struct Key { const char* path; const char* value; const char* needle; };
    static const Key keys[] = {
        {"SYSTEM\\CurrentControlSet\\Services\\Disk\\Enum", "0", "VBOX"},
        {"SYSTEM\\CurrentControlSet\\Services\\Disk\\Enum", "0", "VMWARE"},
        {"SYSTEM\\CurrentControlSet\\Services\\Disk\\Enum", "0", "QEMU"},
        {"HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemManufacturer", "VMware"},
        {"HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemManufacturer", "VirtualBox"},
        {"HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemProductName", "VirtualBox"},
        {"HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemProductName", "VMware"},
        {"HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemManufacturer", "QEMU"},
        {"HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemProductName", "KVM"},
    };
    for (const auto& k : keys) {
        HKEY h = nullptr;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, k.path, 0, KEY_READ, &h) != ERROR_SUCCESS) continue;
        char buf[256] = {};
        DWORD size = sizeof(buf);
        const bool ok = RegQueryValueExA(h, k.value, nullptr, nullptr,
                                         reinterpret_cast<LPBYTE>(buf), &size) == ERROR_SUCCESS;
        RegCloseKey(h);
        if (!ok) continue;
        for (char* p = buf; *p; ++p) *p = char(toupper(static_cast<unsigned char>(*p)));
        if (std::strstr(buf, k.needle)) return true;
    }
    return false;
}

bool vm_drivers() {
    static const char* files[] = {
        "\\SystemRoot\\System32\\drivers\\VBoxMouse.sys",
        "\\SystemRoot\\System32\\drivers\\VBoxGuest.sys",
        "\\SystemRoot\\System32\\drivers\\vmhgfs.sys",
        "\\SystemRoot\\System32\\drivers\\vmmouse.sys",
        "\\SystemRoot\\System32\\drivers\\vmxnet3ndis6.sys",
    };
    for (const char* f : files) {
        if (GetFileAttributesA(f) != INVALID_FILE_ATTRIBUTES) return true;
    }
    return false;
}

bool vm_processes() {
    static const char* procs[] = {"vmtoolsd.exe", "VBoxService.exe", "VBoxTray.exe", "qemu-ga.exe"};
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32 pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32First(snap, &pe)) {
        do {
            for (const char* p : procs) {
                if (_stricmp(pe.szExeFile, p) == 0) { found = true; break; }
            }
            if (found) break;
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

bool vm_mac() {
    ULONG size = 0;
    if (GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                            GAA_FLAG_SKIP_DNS_SERVER,
                             nullptr, nullptr, &size) != ERROR_BUFFER_OVERFLOW) {
        return false;
    }
    std::string buf(size, '\0');
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    if (GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                            GAA_FLAG_SKIP_DNS_SERVER,
                             nullptr, addrs, &size) != NO_ERROR) {
        return false;
    }
    static const unsigned char ouis[][3] = {
        {0x08, 0x00, 0x27}, // VirtualBox
        {0x00, 0x05, 0x69}, // VMware
        {0x00, 0x0C, 0x29}, // VMware
        {0x00, 0x1C, 0x14}, // VMware
        {0x00, 0x50, 0x56}, // VMware
        {0x00, 0x15, 0x5D}, // Hyper-V
        {0x00, 0x1C, 0x42}, // Parallels
        {0x52, 0x54, 0x00}, // QEMU
    };
    for (auto* a = addrs; a; a = a->Next) {
        const auto* mac = a->PhysicalAddress;
        if (a->PhysicalAddressLength < 3) continue;
        for (const auto& oui : ouis) {
            if (mac[0] == oui[0] && mac[1] == oui[1] && mac[2] == oui[2]) return true;
        }
    }
    return false;
}

#else
bool debugger_present() { return false; }
#endif

} // namespace

ProbeReport probe_environment() {
    ProbeReport r;
#ifdef _WIN32
    r.debugger = debugger_present();
    if (cpuid_hypervisor()) { r.vm = true; r.vm_reason = "cpuid hypervisor bit"; }
    if (!r.vm && registry_vm()) { r.vm = true; r.vm_reason = "registry"; }
    if (!r.vm && vm_drivers()) { r.vm = true; r.vm_reason = "vm driver"; }
    if (!r.vm && vm_processes()) { r.vm = true; r.vm_reason = "vm process"; }
    if (!r.vm && vm_mac()) { r.vm = true; r.vm_reason = "vm mac prefix"; }
#endif
    return r;
}

void check_debugger() {
#ifdef _WIN32
    if (debugger_present()) {
        // No message. A debugger does not get told it was noticed.
        TerminateProcess(GetCurrentProcess(), 0);
    }
#endif
}

bool run_startup_checks() {
    const ProbeReport r = probe_environment();
    if (r.debugger) {
        TerminateProcess(GetCurrentProcess(), 0);
        return false;
    }
    if (r.vm) {
        std::fprintf(stderr, "ice: running inside a virtual machine (%s)\n", r.vm_reason.c_str());
    }
    return true;
}

} // namespace ice::harden
