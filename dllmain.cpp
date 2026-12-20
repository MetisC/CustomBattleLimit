#include "pch.h"
#include <windows.h>
#include <Xinput.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <iomanip>
#include <initializer_list>
#include <sstream>
#include <string>
#include <vector>


// =========================================================
// Constants
// =========================================================

constexpr const char* MOD_VERSION = "1.0.3";

// Offset of the battle limit field inside the object compared
// at the patched site. Changes between game updates:
// 0x13FC (1.0.0) -> 0x1414 (1.0.2) -> 0x1424 (1.0.3).
constexpr uint32_t BATTLE_LIMIT_FIELD_OFFSET = 0x1424;
constexpr BYTE LIMIT_OFFSET_B0 =
static_cast<BYTE>(BATTLE_LIMIT_FIELD_OFFSET & 0xFF);
constexpr BYTE LIMIT_OFFSET_B1 =
static_cast<BYTE>((BATTLE_LIMIT_FIELD_OFFSET >> 8) & 0xFF);

constexpr int32_t DEFAULT_BATTLE_LIMIT = 250;
constexpr int32_t MINIMUM_BATTLE_LIMIT = 51;
constexpr int32_t MAXIMUM_BATTLE_LIMIT = 5000;


// =========================================================
// Global module information
// =========================================================

static HMODULE g_thisModule = nullptr;


// =========================================================
// XInput forwarding
// =========================================================

using XInputGetStateFn =
DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

using XInputSetStateFn =
DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);


static HMODULE g_originalXInput = nullptr;

static XInputGetStateFn g_originalGetState = nullptr;
static XInputSetStateFn g_originalSetState = nullptr;

static INIT_ONCE g_xinputInitOnce =
INIT_ONCE_STATIC_INIT;


static BOOL CALLBACK LoadOriginalXInput(
    PINIT_ONCE,
    PVOID,
    PVOID*
)
{
    wchar_t systemDirectory[MAX_PATH]{};

    const UINT length = GetSystemDirectoryW(
        systemDirectory,
        MAX_PATH
    );

    if (length == 0 || length >= MAX_PATH)
        return FALSE;

    std::wstring originalPath = systemDirectory;
    originalPath += L"\\xinput1_3.dll";

    g_originalXInput =
        LoadLibraryW(originalPath.c_str());

    if (!g_originalXInput)
        return FALSE;

    g_originalGetState =
        reinterpret_cast<XInputGetStateFn>(
            GetProcAddress(
                g_originalXInput,
                "XInputGetState"
            )
            );

    g_originalSetState =
        reinterpret_cast<XInputSetStateFn>(
            GetProcAddress(
                g_originalXInput,
                "XInputSetState"
            )
            );

    return
        g_originalGetState != nullptr &&
        g_originalSetState != nullptr;
}


static bool EnsureOriginalXInputLoaded()
{
    return InitOnceExecuteOnce(
        &g_xinputInitOnce,
        LoadOriginalXInput,
        nullptr,
        nullptr
    ) != FALSE;
}


extern "C" DWORD WINAPI XInputGetState(
    _In_ DWORD userIndex,
    _Out_ XINPUT_STATE* state
)
{
    if (!state)
        return ERROR_BAD_ARGUMENTS;

    // Guarantees that the output parameter is initialized
    // even if the original XInput DLL cannot be loaded.
    ZeroMemory(
        state,
        sizeof(XINPUT_STATE)
    );

    if (
        !EnsureOriginalXInputLoaded() ||
        !g_originalGetState
        )
    {
        return ERROR_DEVICE_NOT_CONNECTED;
    }

    return g_originalGetState(
        userIndex,
        state
    );
}


extern "C" DWORD WINAPI XInputSetState(
    _In_ DWORD userIndex,
    _In_ XINPUT_VIBRATION* vibration
)
{
    if (!vibration)
        return ERROR_BAD_ARGUMENTS;

    if (
        !EnsureOriginalXInputLoaded() ||
        !g_originalSetState
        )
    {
        return ERROR_DEVICE_NOT_CONNECTED;
    }

    return g_originalSetState(
        userIndex,
        vibration
    );
}


// =========================================================
// File paths
// =========================================================

static bool GetModuleDirectory(
    std::wstring& directory
)
{
    directory.clear();

    if (!g_thisModule)
        return false;

    std::vector<wchar_t> pathBuffer(32768);

    const DWORD length =
        GetModuleFileNameW(
            g_thisModule,
            pathBuffer.data(),
            static_cast<DWORD>(
                pathBuffer.size()
                )
        );

    if (
        length == 0 ||
        length >= pathBuffer.size()
        )
    {
        return false;
    }

    std::wstring fullPath(
        pathBuffer.data(),
        length
    );

    const size_t separator =
        fullPath.find_last_of(L"\\/");

    if (separator == std::wstring::npos)
        return false;

    directory =
        fullPath.substr(0, separator);

    return true;
}


static bool BuildModuleFilePath(
    const wchar_t* fileName,
    std::wstring& filePath
)
{
    filePath.clear();

    if (!fileName || fileName[0] == L'\0')
        return false;

    std::wstring moduleDirectory;

    if (!GetModuleDirectory(moduleDirectory))
        return false;

    filePath = moduleDirectory;
    filePath += L"\\";
    filePath += fileName;

    return true;
}


// =========================================================
// Robust logger
// =========================================================

static void ResetLogFile()
{
    std::wstring logPath;

    if (
        !BuildModuleFilePath(
            L"CustomBattleLimit.log",
            logPath
        )
        )
    {
        return;
    }

    HANDLE logFile =
        CreateFileW(
            logPath.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ |
            FILE_SHARE_WRITE |
            FILE_SHARE_DELETE,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        );

    if (logFile != INVALID_HANDLE_VALUE)
    {
        CloseHandle(logFile);
    }
}

static void WriteLogLine(
    const std::string& message
)
{
    std::wstring logPath;

    if (
        !BuildModuleFilePath(
            L"CustomBattleLimit.log",
            logPath
        )
        )
    {
        return;
    }

    HANDLE logFile =
        CreateFileW(
            logPath.c_str(),
            FILE_APPEND_DATA,
            FILE_SHARE_READ |
            FILE_SHARE_WRITE |
            FILE_SHARE_DELETE,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        );

    if (logFile == INVALID_HANDLE_VALUE)
        return;

    std::string completeLine = message;
    completeLine += "\r\n";

    DWORD bytesWritten = 0;

    WriteFile(
        logFile,
        completeLine.data(),
        static_cast<DWORD>(
            completeLine.size()
            ),
        &bytesWritten,
        nullptr
    );

    FlushFileBuffers(logFile);
    CloseHandle(logFile);
}


static std::string ToHexString(
    uintptr_t value
)
{
    std::ostringstream stream;

    stream
        << "0x"
        << std::hex
        << std::uppercase
        << value;

    return stream.str();
}


// =========================================================
// Configuration
// =========================================================

enum class ConfigurationResult
{
    FileNotFound,
    Valid,
    Invalid
};


static bool ParseBattleLimit(
    const wchar_t* text,
    int32_t& result
)
{
    result = DEFAULT_BATTLE_LIMIT;

    if (!text || text[0] == L'\0')
        return false;

    wchar_t* endPointer = nullptr;

    const long parsedValue =
        std::wcstol(
            text,
            &endPointer,
            10
        );

    if (endPointer == text)
        return false;

    while (
        endPointer &&
        *endPointer != L'\0' &&
        std::iswspace(*endPointer)
        )
    {
        ++endPointer;
    }

    if (
        !endPointer ||
        *endPointer != L'\0'
        )
    {
        return false;
    }

    if (
        parsedValue <
        MINIMUM_BATTLE_LIMIT ||
        parsedValue >
        MAXIMUM_BATTLE_LIMIT
        )
    {
        return false;
    }

    result =
        static_cast<int32_t>(
            parsedValue
            );

    return true;
}


static ConfigurationResult LoadBattleLimit(
    int32_t& battleLimit
)
{
    battleLimit = DEFAULT_BATTLE_LIMIT;

    std::wstring iniPath;

    if (
        !BuildModuleFilePath(
            L"CustomBattleLimit.ini",
            iniPath
        )
        )
    {
        return ConfigurationResult::Invalid;
    }

    const DWORD attributes =
        GetFileAttributesW(
            iniPath.c_str()
        );

    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        return ConfigurationResult::FileNotFound;
    }

    if (
        (attributes &
            FILE_ATTRIBUTE_DIRECTORY) != 0
        )
    {
        return ConfigurationResult::Invalid;
    }

    wchar_t valueBuffer[128]{};

    const DWORD charactersRead =
        GetPrivateProfileStringW(
            L"CustomBattleLimit",
            L"Limit",
            L"",
            valueBuffer,
            static_cast<DWORD>(
                std::size(valueBuffer)
                ),
            iniPath.c_str()
        );

    if (charactersRead == 0)
        return ConfigurationResult::Invalid;

    int32_t parsedLimit =
        DEFAULT_BATTLE_LIMIT;

    if (
        !ParseBattleLimit(
            valueBuffer,
            parsedLimit
        )
        )
    {
        return ConfigurationResult::Invalid;
    }

    battleLimit = parsedLimit;

    return ConfigurationResult::Valid;
}


// =========================================================
// Executable section lookup
// =========================================================

struct MemorySection
{
    BYTE* address = nullptr;
    size_t size = 0;
};


static bool GetTextSection(
    HMODULE executableModule,
    MemorySection& result
)
{
    result = {};

    if (!executableModule)
        return false;

    auto* moduleBase =
        reinterpret_cast<BYTE*>(
            executableModule
            );

    auto* dosHeader =
        reinterpret_cast<IMAGE_DOS_HEADER*>(
            moduleBase
            );

    if (
        dosHeader->e_magic !=
        IMAGE_DOS_SIGNATURE
        )
    {
        return false;
    }

    if (dosHeader->e_lfanew <= 0)
        return false;

    auto* ntHeaders =
        reinterpret_cast<IMAGE_NT_HEADERS*>(
            moduleBase +
            dosHeader->e_lfanew
            );

    if (
        ntHeaders->Signature !=
        IMAGE_NT_SIGNATURE
        )
    {
        return false;
    }

    IMAGE_SECTION_HEADER* sectionHeader =
        IMAGE_FIRST_SECTION(ntHeaders);

    for (
        WORD index = 0;
        index <
        ntHeaders->FileHeader.NumberOfSections;
        ++index
        )
    {
        char sectionName[9]{};

        std::memcpy(
            sectionName,
            sectionHeader[index].Name,
            8
        );

        if (
            std::strcmp(
                sectionName,
                ".text"
            ) != 0
            )
        {
            continue;
        }

        const size_t sectionSize =
            static_cast<size_t>(
                sectionHeader[index]
                .Misc.VirtualSize
                );

        if (sectionSize == 0)
            return false;

        result.address =
            moduleBase +
            sectionHeader[index]
            .VirtualAddress;

        result.size = sectionSize;

        return true;
    }

    return false;
}


// =========================================================
// Pattern scan
// =========================================================

static BYTE* FindPattern(
    const MemorySection& section,
    const BYTE* pattern,
    size_t patternSize,
    size_t& matchCount
)
{
    matchCount = 0;

    if (
        !section.address ||
        !pattern ||
        patternSize == 0 ||
        section.size < patternSize
        )
    {
        return nullptr;
    }

    BYTE* firstMatch = nullptr;
    size_t currentOffset = 0;

    while (currentOffset < section.size)
    {
        BYTE* currentAddress =
            section.address +
            currentOffset;

        MEMORY_BASIC_INFORMATION memoryInfo{};

        const SIZE_T queryResult =
            VirtualQuery(
                currentAddress,
                &memoryInfo,
                sizeof(memoryInfo)
            );

        if (queryResult == 0)
            break;

        BYTE* regionStart =
            reinterpret_cast<BYTE*>(
                memoryInfo.BaseAddress
                );

        BYTE* regionEnd =
            regionStart +
            memoryInfo.RegionSize;

        BYTE* sectionEnd =
            section.address +
            section.size;

        if (regionEnd > sectionEnd)
            regionEnd = sectionEnd;

        const bool committed =
            memoryInfo.State == MEM_COMMIT;

        const bool inaccessible =
            (memoryInfo.Protect &
                PAGE_NOACCESS) != 0 ||
            (memoryInfo.Protect &
                PAGE_GUARD) != 0;

        if (committed && !inaccessible)
        {
            BYTE* scanStart =
                currentAddress;

            const size_t regionSize =
                static_cast<size_t>(
                    regionEnd - scanStart
                    );

            if (regionSize >= patternSize)
            {
                const size_t lastOffset =
                    regionSize -
                    patternSize;

                for (
                    size_t offset = 0;
                    offset <= lastOffset;
                    ++offset
                    )
                {
                    BYTE* candidate =
                        scanStart + offset;

                    if (
                        std::memcmp(
                            candidate,
                            pattern,
                            patternSize
                        ) == 0
                        )
                    {
                        ++matchCount;

                        if (!firstMatch)
                            firstMatch =
                            candidate;
                    }
                }
            }
        }

        if (regionEnd <= currentAddress)
            break;

        currentOffset =
            static_cast<size_t>(
                regionEnd -
                section.address
                );
    }

    return firstMatch;
}


// =========================================================
// Machine-code helpers
// =========================================================

static void AppendBytes(
    std::vector<BYTE>& destination,
    std::initializer_list<BYTE> bytes
)
{
    destination.insert(
        destination.end(),
        bytes.begin(),
        bytes.end()
    );
}


static void AppendUInt64(
    std::vector<BYTE>& destination,
    uint64_t value
)
{
    for (size_t index = 0; index < 8; ++index)
    {
        destination.push_back(
            static_cast<BYTE>(
                (value >>
                    (index * 8)) &
                0xFF
                )
        );
    }
}


static void AppendAbsoluteJump(
    std::vector<BYTE>& destination,
    const void* destinationAddress
)
{
    AppendBytes(
        destination,
        {
            0xFF, 0x25,
            0x00, 0x00,
            0x00, 0x00
        }
    );

    AppendUInt64(
        destination,
        reinterpret_cast<uint64_t>(
            destinationAddress
            )
    );
}


// =========================================================
// Hook installation
// =========================================================

enum class HookResult
{
    Success,
    InvalidArguments,
    UnexpectedTargetBytes,
    InvalidBranchInstruction,
    AllocationFailed,
    CaveProtectionFailed,
    TargetProtectionFailed,
    CaveVerificationFailed,
    TargetVerificationFailed,
    TargetProtectionRestoreFailed
};


struct HookInformation
{
    BYTE* targetAddress = nullptr;
    BYTE* codeCaveAddress = nullptr;
    BYTE* originalBranchTarget = nullptr;
    BYTE* returnAddress = nullptr;
};


static HookResult InstallCustomBattleHook(
    BYTE* targetAddress,
    int32_t battleLimit,
    HookInformation& information
)
{
    information = {};

    if (
        !targetAddress ||
        battleLimit <
        MINIMUM_BATTLE_LIMIT ||
        battleLimit >
        MAXIMUM_BATTLE_LIMIT
        )
    {
        return HookResult::InvalidArguments;
    }

    constexpr std::array<BYTE, 11>
        expectedBeginning =
    {
        0x8B, 0x81, LIMIT_OFFSET_B0, LIMIT_OFFSET_B1,
        0x00, 0x00,

        0x39, 0x41, 0x38,

        0x0F, 0x8C
    };

    if (
        std::memcmp(
            targetAddress,
            expectedBeginning.data(),
            expectedBeginning.size()
        ) != 0
        )
    {
        return HookResult::
            UnexpectedTargetBytes;
    }

    constexpr size_t overwrittenSize = 15;

    std::array<BYTE, overwrittenSize>
        originalBytes{};

    std::memcpy(
        originalBytes.data(),
        targetAddress,
        overwrittenSize
    );

    if (
        originalBytes[9] != 0x0F ||
        originalBytes[10] != 0x8C
        )
    {
        return HookResult::
            InvalidBranchInstruction;
    }

    int32_t originalDisplacement = 0;

    std::memcpy(
        &originalDisplacement,
        targetAddress + 11,
        sizeof(originalDisplacement)
    );

    BYTE* returnAddress =
        targetAddress +
        overwrittenSize;

    BYTE* originalBranchTarget =
        returnAddress +
        originalDisplacement;

    std::vector<BYTE> caveCode;
    caveCode.reserve(64);

    // mov dword ptr [rcx+BATTLE_LIMIT_FIELD_OFFSET], battleLimit
    AppendBytes(
        caveCode,
        {
            0xC7, 0x81,
            LIMIT_OFFSET_B0, LIMIT_OFFSET_B1,
            0x00, 0x00
        }
    );

    const uint32_t unsignedLimit =
        static_cast<uint32_t>(
            battleLimit
            );

    caveCode.push_back(
        static_cast<BYTE>(
            unsignedLimit & 0xFF
            )
    );

    caveCode.push_back(
        static_cast<BYTE>(
            (unsignedLimit >> 8) &
            0xFF
            )
    );

    caveCode.push_back(
        static_cast<BYTE>(
            (unsignedLimit >> 16) &
            0xFF
            )
    );

    caveCode.push_back(
        static_cast<BYTE>(
            (unsignedLimit >> 24) &
            0xFF
            )
    );

    // mov eax,[rcx+BATTLE_LIMIT_FIELD_OFFSET]
    AppendBytes(
        caveCode,
        {
            0x8B, 0x81,
            LIMIT_OFFSET_B0, LIMIT_OFFSET_B1,
            0x00, 0x00
        }
    );

    // cmp [rcx+38],eax
    AppendBytes(
        caveCode,
        {
            0x39, 0x41, 0x38
        }
    );

    // Skip the allowed branch when count >= limit.
    AppendBytes(
        caveCode,
        {
            0x7D, 0x0E
        }
    );

    AppendAbsoluteJump(
        caveCode,
        originalBranchTarget
    );

    AppendAbsoluteJump(
        caveCode,
        returnAddress
    );

    BYTE* codeCave =
        reinterpret_cast<BYTE*>(
            VirtualAlloc(
                nullptr,
                caveCode.size(),
                MEM_COMMIT |
                MEM_RESERVE,
                PAGE_READWRITE
            )
            );

    if (!codeCave)
        return HookResult::AllocationFailed;

    std::memcpy(
        codeCave,
        caveCode.data(),
        caveCode.size()
    );

    if (
        std::memcmp(
            codeCave,
            caveCode.data(),
            caveCode.size()
        ) != 0
        )
    {
        VirtualFree(
            codeCave,
            0,
            MEM_RELEASE
        );

        return HookResult::
            CaveVerificationFailed;
    }

    DWORD caveOldProtection = 0;

    if (
        !VirtualProtect(
            codeCave,
            caveCode.size(),
            PAGE_EXECUTE_READ,
            &caveOldProtection
        )
        )
    {
        VirtualFree(
            codeCave,
            0,
            MEM_RELEASE
        );

        return HookResult::
            CaveProtectionFailed;
    }

    FlushInstructionCache(
        GetCurrentProcess(),
        codeCave,
        caveCode.size()
    );

    std::vector<BYTE> targetPatch;
    targetPatch.reserve(overwrittenSize);

    AppendAbsoluteJump(
        targetPatch,
        codeCave
    );

    targetPatch.push_back(0x90);

    if (
        targetPatch.size() !=
        overwrittenSize
        )
    {
        VirtualFree(
            codeCave,
            0,
            MEM_RELEASE
        );

        return HookResult::
            InvalidArguments;
    }

    if (
        std::memcmp(
            targetAddress,
            originalBytes.data(),
            originalBytes.size()
        ) != 0
        )
    {
        VirtualFree(
            codeCave,
            0,
            MEM_RELEASE
        );

        return HookResult::
            UnexpectedTargetBytes;
    }

    DWORD targetOldProtection = 0;

    if (
        !VirtualProtect(
            targetAddress,
            targetPatch.size(),
            PAGE_EXECUTE_READWRITE,
            &targetOldProtection
        )
        )
    {
        VirtualFree(
            codeCave,
            0,
            MEM_RELEASE
        );

        return HookResult::
            TargetProtectionFailed;
    }

    std::memcpy(
        targetAddress,
        targetPatch.data(),
        targetPatch.size()
    );

    FlushInstructionCache(
        GetCurrentProcess(),
        targetAddress,
        targetPatch.size()
    );

    if (
        std::memcmp(
            targetAddress,
            targetPatch.data(),
            targetPatch.size()
        ) != 0
        )
    {
        std::memcpy(
            targetAddress,
            originalBytes.data(),
            originalBytes.size()
        );

        FlushInstructionCache(
            GetCurrentProcess(),
            targetAddress,
            originalBytes.size()
        );

        DWORD ignoredProtection = 0;

        VirtualProtect(
            targetAddress,
            originalBytes.size(),
            targetOldProtection,
            &ignoredProtection
        );

        VirtualFree(
            codeCave,
            0,
            MEM_RELEASE
        );

        return HookResult::
            TargetVerificationFailed;
    }

    DWORD ignoredProtection = 0;

    if (
        !VirtualProtect(
            targetAddress,
            targetPatch.size(),
            targetOldProtection,
            &ignoredProtection
        )
        )
    {
        information.targetAddress =
            targetAddress;

        information.codeCaveAddress =
            codeCave;

        information.originalBranchTarget =
            originalBranchTarget;

        information.returnAddress =
            returnAddress;

        return HookResult::
            TargetProtectionRestoreFailed;
    }

    information.targetAddress =
        targetAddress;

    information.codeCaveAddress =
        codeCave;

    information.originalBranchTarget =
        originalBranchTarget;

    information.returnAddress =
        returnAddress;

    return HookResult::Success;
}


// =========================================================
// Main mod thread
// =========================================================

DWORD WINAPI MainThread(LPVOID)
{

    ResetLogFile();
    WriteLogLine(
        "----------------------------------------"
    );

    WriteLogLine(
        std::string("Mod version: ") +
        MOD_VERSION
    );

    WriteLogLine(
        "Safety mode: fail-closed."
    );

    int32_t configuredLimit =
        DEFAULT_BATTLE_LIMIT;

    const ConfigurationResult
        configurationResult =
        LoadBattleLimit(
            configuredLimit
        );

    switch (configurationResult)
    {
    case ConfigurationResult::FileNotFound:
        WriteLogLine(
            "Configuration file not found. Using default limit: 250."
        );
        break;

    case ConfigurationResult::Valid:
        WriteLogLine(
            "Configuration file loaded successfully."
        );
        break;

    case ConfigurationResult::Invalid:
        configuredLimit =
            DEFAULT_BATTLE_LIMIT;

        WriteLogLine(
            "WARNING: Invalid configuration value. Using default limit: 250."
        );
        break;
    }

    WriteLogLine(
        "Configured battle limit: " +
        std::to_string(configuredLimit)
    );

    HMODULE executableModule =
        GetModuleHandleW(nullptr);

    if (!executableModule)
    {
        WriteLogLine(
            "ERROR: Could not obtain the main executable module."
        );

        WriteLogLine(
            "No memory was modified."
        );

        return 0;
    }

    MemorySection textSection{};

    if (
        !GetTextSection(
            executableModule,
            textSection
        )
        )
    {
        WriteLogLine(
            "ERROR: Could not locate the executable .text section."
        );

        WriteLogLine(
            "No memory was modified."
        );

        return 0;
    }

    constexpr std::array<BYTE, 10>
        searchPattern =
    {
        0x8B, 0x81, LIMIT_OFFSET_B0, LIMIT_OFFSET_B1,
        0x00, 0x00,

        0x39, 0x41, 0x38,

        0x0F
    };

    size_t matchCount = 0;

    BYTE* match =
        FindPattern(
            textSection,
            searchPattern.data(),
            searchPattern.size(),
            matchCount
        );

    WriteLogLine(
        "Pattern matches found: " +
        std::to_string(matchCount)
    );

    if (
        matchCount != 1 ||
        !match
        )
    {
        WriteLogLine(
            "ERROR: The supported pattern was not found exactly once."
        );

        WriteLogLine(
            "This game build will not be patched."
        );

        WriteLogLine(
            "No memory was modified."
        );

        return 0;
    }

    const uintptr_t moduleBase =
        reinterpret_cast<uintptr_t>(
            executableModule
            );

    const uintptr_t matchAddress =
        reinterpret_cast<uintptr_t>(
            match
            );

    const uintptr_t relativeOffset =
        matchAddress - moduleBase;

    //WriteLogLine(
    //    "Pattern address: " +
    //    ToHexString(matchAddress)
    //);

    //WriteLogLine(
    //    "Relative executable offset: " +
    //    ToHexString(relativeOffset)
    //);

    HookInformation hookInformation{};

    const HookResult result =
        InstallCustomBattleHook(
            match,
            configuredLimit,
            hookInformation
        );

    switch (result)
    {
    case HookResult::Success:
        WriteLogLine(
            "Custom Battle limit hook installed successfully."
        );

        WriteLogLine(
            "The runtime limit will be set to " +
            std::to_string(configuredLimit) +
            " when the game checks it."
        );
        break;

    case HookResult::InvalidArguments:
        WriteLogLine(
            "ERROR: Invalid hook arguments."
        );

        WriteLogLine(
            "No memory was modified."
        );
        break;

    case HookResult::UnexpectedTargetBytes:
        WriteLogLine(
            "ERROR: The target instruction bytes were not exactly as expected."
        );

        WriteLogLine(
            "No memory was modified."
        );
        break;

    case HookResult::InvalidBranchInstruction:
        WriteLogLine(
            "ERROR: The expected conditional branch was not present."
        );

        WriteLogLine(
            "No memory was modified."
        );
        break;

    case HookResult::AllocationFailed:
        WriteLogLine(
            "ERROR: Could not allocate hook memory."
        );

        WriteLogLine(
            "No game code was modified."
        );
        break;

    case HookResult::CaveProtectionFailed:
        WriteLogLine(
            "ERROR: Could not mark the hook memory as executable."
        );

        WriteLogLine(
            "No game code was modified."
        );
        break;

    case HookResult::TargetProtectionFailed:
        WriteLogLine(
            "ERROR: Windows refused access to the target code."
        );

        WriteLogLine(
            "No game code was modified."
        );
        break;

    case HookResult::CaveVerificationFailed:
        WriteLogLine(
            "ERROR: Hook code verification failed."
        );

        WriteLogLine(
            "No game code was modified."
        );
        break;

    case HookResult::TargetVerificationFailed:
        WriteLogLine(
            "ERROR: Target patch verification failed."
        );

        WriteLogLine(
            "A rollback to the original bytes was attempted."
        );
        break;

    case HookResult::TargetProtectionRestoreFailed:
        WriteLogLine(
            "WARNING: The hook was installed, but the original page protection could not be restored."
        );
        break;
    }

    if (
        result == HookResult::Success ||
        result ==
        HookResult::
        TargetProtectionRestoreFailed
        )
    {
        //WriteLogLine(
        //    "Hook memory address: " +
        //    ToHexString(
        //        reinterpret_cast<uintptr_t>(
        //            hookInformation
        //            .codeCaveAddress
        //            )
        //    )
        //);
    }

    WriteLogLine(
        "Initialization finished."
    );

    return 0;
}


// =========================================================
// DLL entry point
// =========================================================

BOOL APIENTRY DllMain(
    HMODULE module,
    DWORD reason,
    LPVOID
)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_thisModule = module;

        DisableThreadLibraryCalls(module);

        HANDLE threadHandle =
            CreateThread(
                nullptr,
                0,
                MainThread,
                nullptr,
                0,
                nullptr
            );

        if (threadHandle)
        {
            CloseHandle(threadHandle);
        }
    }

    return TRUE;
}