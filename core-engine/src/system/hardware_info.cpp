// folder location: core-engine/src/system/hardware_info.cpp
#include "system/hardware_info.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#elif defined(__APPLE__)
    #include <CoreFoundation/CoreFoundation.h>
    #include <IOKit/IOKitLib.h>
    #include <sys/sysctl.h>
#endif

namespace macms::system {

namespace {

std::string trimString(std::string s) {
    while (!s.empty() && (s.back() == '\0' || std::isspace(static_cast<unsigned char>(s.back())))) {
        s.pop_back();
    }
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    return s.substr(start);
}

// Maps Apple board identifiers to marketing family names ("MacBook Pro", "MacBook Air", "MacBook Neo").
std::string resolveFamilyName(const std::string& boardId) {
    if (boardId.rfind("MacBookPro", 0) == 0) return "MacBook Pro";
    if (boardId.rfind("MacBookAir", 0) == 0) return "MacBook Air";
    if (boardId.rfind("MacBookNeo", 0) == 0) return "MacBook Neo";
    if (boardId.rfind("MacBook", 0) == 0)    return "MacBook";
    return "MacBook";
}

// Maps Apple board identifiers to physical A-numbers printed on the bottom case.
std::string resolveAModelNumber(const std::string& boardId) {
    static const std::unordered_map<std::string, std::string> kModelMap = {
        {"MacBookPro11,4", "A1398"}, {"MacBookPro11,5", "A1398"},
        {"MacBookPro13,1", "A1708"}, {"MacBookPro13,2", "A1706"},
        {"MacBookPro13,3", "A1707"}, {"MacBookPro14,1", "A1708"},
        {"MacBookPro14,2", "A1706"}, {"MacBookPro14,3", "A1707"},
        {"MacBookPro15,1", "A1990"}, {"MacBookPro15,2", "A1989"},
        {"MacBookPro15,3", "A1990"}, {"MacBookPro15,4", "A2159"},
        {"MacBookPro16,1", "A2141"}, {"MacBookPro16,2", "A2251"},
        {"MacBookPro16,3", "A2289"}, {"MacBookPro16,4", "A2141"},
        {"MacBookAir7,2",  "A1466"}, {"MacBookAir8,1",  "A1932"},
        {"MacBookAir8,2",  "A1932"}, {"MacBookAir9,1",  "A2179"},
        {"MacBookAir10,1", "A2337"}, {"MacBook10,1",    "A1534"}
    };

    auto it = kModelMap.find(boardId);
    return (it != kModelMap.end()) ? it->second : "";
}

#ifdef _WIN32
// Reads Apple board identifier (e.g., "MacBookPro13,3") from Windows BIOS registry keys.
std::string readWinBoardIdentifier() {
    char buffer[128]{};
    DWORD size = sizeof(buffer);
    if (RegGetValueA(HKEY_LOCAL_MACHINE,
                     "HARDWARE\\DESCRIPTION\\System\\BIOS",
                     "SystemProductName",
                     RRF_RT_REG_SZ,
                     nullptr,
                     buffer,
                     &size) == ERROR_SUCCESS) {
        return trimString(buffer);
    }
    return "MacBook";
}

// Reads hardware serial number from SMBIOS Type 1 (System Information) without WMI overhead.
std::string readWinSmbiosSerial() {
    const DWORD signature = ('R' << 24) | ('S' << 16) | ('M' << 8) | 'B';
    const UINT required = GetSystemFirmwareTable(signature, 0, nullptr, 0);
    if (required < 16) return "";

    std::vector<uint8_t> raw(required, 0);
    if (GetSystemFirmwareTable(signature, 0, raw.data(), required) != required) {
        return "";
    }

    // RawSMBIOSData header is 8 bytes; SMBIOS structures start at offset 8.
    size_t offset = 8;
    while (offset + 4 <= raw.size()) {
        const uint8_t type = raw[offset];
        const uint8_t len  = raw[offset + 1];
        if (len < 4 || offset + len > raw.size()) break;

        if (type == 1 && len >= 8) {
            const uint8_t serialIdx = raw[offset + 7]; // SMBIOS Type 1 offset 0x07 = Serial Number string index
            size_t strStart = offset + len;
            uint8_t currentIdx = 1;

            while (strStart < raw.size()) {
                if (raw[strStart] == 0) {
                    if (strStart + 1 < raw.size() && raw[strStart + 1] == 0) break;
                    ++strStart;
                    continue;
                }
                const char* strPtr = reinterpret_cast<const char*>(&raw[strStart]);
                const size_t strLen = strnlen(strPtr, raw.size() - strStart);
                if (currentIdx == serialIdx) {
                    return trimString(std::string(strPtr, strLen));
                }
                strStart += strLen + 1;
                ++currentIdx;
            }
        }

        // Advance past double-null terminator to next SMBIOS table
        size_t next = offset + len;
        while (next + 1 < raw.size() && !(raw[next] == 0 && raw[next + 1] == 0)) {
            ++next;
        }
        offset = next + 2;
    }
    return "";
}
#endif

} // namespace

DeviceIdentity HardwareInfo::detect() {
    DeviceIdentity id{};

#ifdef _WIN32
    id.boardIdentifier = readWinBoardIdentifier();
    id.serialNumber    = readWinSmbiosSerial();
#elif defined(__APPLE__)
    char modelBuf[128]{};
    size_t modelLen = sizeof(modelBuf);
    if (sysctlbyname("hw.model", modelBuf, &modelLen, nullptr, 0) == 0) {
        id.boardIdentifier = trimString(modelBuf);
    }

    io_service_t platformExpert = IOServiceGetMatchingService(
        0, IOServiceMatching("IOPlatformExpertDevice"));
    if (platformExpert != 0) {
        CFTypeRef serialRef = IORegistryEntryCreateCFProperty(
            platformExpert, CFSTR("IOPlatformSerialNumber"), kCFAllocatorDefault, 0);
        if (serialRef != nullptr && CFGetTypeID(serialRef) == CFStringGetTypeID()) {
            char serialBuf[64]{};
            if (CFStringGetCString(static_cast<CFStringRef>(serialRef),
                                   serialBuf, sizeof(serialBuf), kCFStringEncodingUTF8)) {
                id.serialNumber = trimString(serialBuf);
            }
        }
        if (serialRef != nullptr) CFRelease(serialRef);
        IOObjectRelease(platformExpert);
    }
#endif

    id.familyName  = resolveFamilyName(id.boardIdentifier);
    id.modelNumber = resolveAModelNumber(id.boardIdentifier);

    // Format example: "MacBook Pro A1707 (C02XXXXXXX)" or "MacBook Air (MacBookAir10,1)"
    std::string label = id.familyName;
    if (!id.modelNumber.empty()) {
        label += " " + id.modelNumber;
    } else if (!id.boardIdentifier.empty() && id.boardIdentifier != "Unknown") {
        label += " " + id.boardIdentifier;
    }

    if (!id.serialNumber.empty() && id.serialNumber != "System Serial Number") {
        label += " (" + id.serialNumber + ")";
    }

    id.displayLabel = label;
    return id;
}

} // end of namespace macms::system