// Folder location: core-engine/include/system/hardware_info.hpp
#pragma once

#include <string>

namespace macms::system {

// [ADD!] Holds the detected MacBook family, A-model number, and hardware serial number.
struct DeviceIdentity {
    std::string familyName{"MacBook"};         // e.g., "MacBook Pro", "MacBook Air", "MacBook Neo"
    std::string boardIdentifier{"Unknown"};    // e.g., "MacBookPro13,3", "MacBookAir10,1"
    std::string modelNumber{};                 // e.g., "A1707" (empty if unmapped)
    std::string serialNumber{};                // e.g., "C02..." from SMBIOS / IOKit
    std::string smbiosBoardId{};               // e.g., "Mac-XXXXXXX" from SMBIOS / IOKit
    std::string displayLabel{"MacBook"};       // Formatted header string, e.g., "MacBook Pro A1707 (C02...)"
};

class HardwareInfo {
public:
    // QUERIES Windows SMBIOS/Registry or macOS sysctl/IOKit once and formats displayLabel.
    static DeviceIdentity detect(); 
};

} // end of namespace macms::system