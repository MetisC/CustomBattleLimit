#include "pch.h"
#include "LimitDetector.h"
#include <windows.h>
#include <Xinput.h>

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

constexpr const char* MOD_VERSION = "1.1.0";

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
// Game code lookup
// =========================================================

static std::vector<CodeRange> GetReadableRanges(
    const MemorySection& section
)
{
    std::vector<CodeRange> ranges;

    BYTE* const sectionEnd =
        section.address +
        section.size;

    BYTE* currentAddress = section.address;

    while (currentAddress < sectionEnd)
    {
        MEMORY_BASIC_INFORMATION memoryInfo{};

        const SIZE_T queryResult =
            VirtualQuery(
                currentAddress,
                &memoryInfo,
                sizeof(memoryInfo)
            );

        if (queryResult == 0)
            break;

        BYTE* regionEnd =
            reinterpret_cast<BYTE*>(
                memoryInfo.BaseAddress
                ) +
            memoryInfo.RegionSize;

        if (regionEnd > sectionEnd)
            regionEnd = sectionEnd;

        if (regionEnd <= currentAddress)
            break;

        const bool committed =
            memoryInfo.State == MEM_COMMIT;

        const bool inaccessible =
            (memoryInfo.Protect &
                PAGE_NOACCESS) != 0 ||
            (memoryInfo.Protect &
                PAGE_GUARD) != 0;

        if (committed && !inaccessible)
        {
            // Regions that only differ in their protection are
            // still contiguous code.
            if (
                !ranges.empty() &&
                ranges.back().end == currentAddress
                )
            {
                ranges.back().end = regionEnd;
            }
            else
            {
                ranges.push_back(
                    { currentAddress, regionEnd }
                );
            }
        }

        currentAddress = regionEnd;
    }

    return ranges;
}


static const uint8_t* FindFunctionStart(
    const uint8_t* address
)
{
    DWORD64 imageBase = 0;

    const RUNTIME_FUNCTION* function =
        RtlLookupFunctionEntry(
            reinterpret_cast<DWORD64>(address),
            &imageBase,
            nullptr
        );

    if (!function)
        return nullptr;

    return reinterpret_cast<const uint8_t*>(
        imageBase + function->BeginAddress
        );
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


static void AppendUInt32(
    std::vector<BYTE>& destination,
    uint32_t value
)
{
    for (size_t index = 0; index < 4; ++index)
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
// Game code patching
// =========================================================

enum class PatchResult
{
    Success,
    InvalidArguments,
    UnexpectedTargetBytes,
    AllocationFailed,
    CaveProtectionFailed,
    CaveVerificationFailed,
    TargetProtectionFailed,
    TargetVerificationFailed,
    TargetProtectionRestoreFailed
};


static bool IsPatchActive(PatchResult result)
{
    return
        result == PatchResult::Success ||
        result ==
        PatchResult::
        TargetProtectionRestoreFailed;
}


// Nothing is written unless the target still contains the
// expected bytes. A failed write is rolled back.
static PatchResult ReplaceGameCode(
    BYTE* targetAddress,
    const std::vector<BYTE>& expectedBytes,
    const std::vector<BYTE>& newBytes
)
{
    if (
        !targetAddress ||
        expectedBytes.empty() ||
        expectedBytes.size() != newBytes.size()
        )
    {
        return PatchResult::InvalidArguments;
    }

    if (
        std::memcmp(
            targetAddress,
            expectedBytes.data(),
            expectedBytes.size()
        ) != 0
        )
    {
        return PatchResult::
            UnexpectedTargetBytes;
    }

    DWORD oldProtection = 0;

    if (
        !VirtualProtect(
            targetAddress,
            newBytes.size(),
            PAGE_EXECUTE_READWRITE,
            &oldProtection
        )
        )
    {
        return PatchResult::
            TargetProtectionFailed;
    }

    std::memcpy(
        targetAddress,
        newBytes.data(),
        newBytes.size()
    );

    const bool written =
        std::memcmp(
            targetAddress,
            newBytes.data(),
            newBytes.size()
        ) == 0;

    if (!written)
    {
        std::memcpy(
            targetAddress,
            expectedBytes.data(),
            expectedBytes.size()
        );
    }

    FlushInstructionCache(
        GetCurrentProcess(),
        targetAddress,
        newBytes.size()
    );

    DWORD ignoredProtection = 0;

    const bool protectionRestored =
        VirtualProtect(
            targetAddress,
            newBytes.size(),
            oldProtection,
            &ignoredProtection
        ) != FALSE;

    if (!written)
    {
        return PatchResult::
            TargetVerificationFailed;
    }

    if (!protectionRestored)
    {
        return PatchResult::
            TargetProtectionRestoreFailed;
    }

    return PatchResult::Success;
}


// =========================================================
// Patch 1: default limit
// =========================================================

// The constructor stores this value in every new object, so
// changing it is enough for all the checks in the game.
static PatchResult PatchDefaultLimit(
    const LimitCandidate& battleLimit,
    int32_t newLimit
)
{
    std::vector<BYTE> originalValue;

    AppendUInt32(
        originalValue,
        static_cast<uint32_t>(
            battleLimit.defaultLimit
            )
    );

    std::vector<BYTE> newValue;

    AppendUInt32(
        newValue,
        static_cast<uint32_t>(newLimit)
    );

    return ReplaceGameCode(
        const_cast<BYTE*>(
            battleLimit.defaultLimitAddress
            ),
        originalValue,
        newValue
    );
}


// =========================================================
// Patch 2: hook in one of the checks
//
// Also covers objects created before patch 1 was applied.
// =========================================================

// Limit stored in the object when the hook ran for the first
// time, or 0 if it has not run yet. Written by the hook.
static volatile LONG g_limitAtFirstCheck = 0;


static std::vector<BYTE> BuildLimitCheckCode(
    const LimitCandidate& battleLimit
)
{
    std::vector<BYTE> code;

    // mov eax,[rcx+limit]
    AppendBytes(
        code,
        {
            0x8B, 0x81
        }
    );

    AppendUInt32(
        code,
        battleLimit.limitOffset
    );

    // cmp [rcx+count],eax
    AppendBytes(
        code,
        {
            0x39, 0x41,
            static_cast<BYTE>(
                battleLimit.countOffset
                )
        }
    );

    return code;
}


// The hook only supports a check with these registers, followed
// by a long jl to the code that allows creating the battle.
static BYTE* FindHookTarget(
    const LimitCandidate& battleLimit,
    size_t& matchCount
)
{
    std::vector<BYTE> expectedCode =
        BuildLimitCheckCode(battleLimit);

    AppendBytes(
        expectedCode,
        {
            0x0F, 0x8C
        }
    );

    matchCount = 0;
    BYTE* firstMatch = nullptr;

    for (const BYTE* check : battleLimit.checks)
    {
        if (
            std::memcmp(
                check,
                expectedCode.data(),
                expectedCode.size()
            ) == 0
            )
        {
            ++matchCount;

            if (!firstMatch)
                firstMatch =
                const_cast<BYTE*>(check);
        }
    }

    return
        matchCount == 1
        ? firstMatch
        : nullptr;
}


// The target must come from FindHookTarget.
static PatchResult InstallCustomBattleHook(
    BYTE* targetAddress,
    const LimitCandidate& battleLimit,
    int32_t newLimit
)
{
    if (!targetAddress)
        return PatchResult::InvalidArguments;

    constexpr size_t overwrittenSize = 15;

    const std::vector<BYTE> originalBytes(
        targetAddress,
        targetAddress + overwrittenSize
    );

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

    const uint64_t firstCheckAddress =
        reinterpret_cast<uint64_t>(
            &g_limitAtFirstCheck
            );

    std::vector<BYTE> caveCode;
    caveCode.reserve(96);

    // mov eax,[g_limitAtFirstCheck]
    AppendBytes(
        caveCode,
        {
            0xA1
        }
    );

    AppendUInt64(
        caveCode,
        firstCheckAddress
    );

    // test eax,eax
    // Skip the next two instructions after the first check.
    AppendBytes(
        caveCode,
        {
            0x85, 0xC0,
            0x75, 0x0F
        }
    );

    // mov eax,[rcx+limit]
    AppendBytes(
        caveCode,
        {
            0x8B, 0x81
        }
    );

    AppendUInt32(
        caveCode,
        battleLimit.limitOffset
    );

    // mov [g_limitAtFirstCheck],eax
    AppendBytes(
        caveCode,
        {
            0xA3
        }
    );

    AppendUInt64(
        caveCode,
        firstCheckAddress
    );

    // mov dword ptr [rcx+limit],newLimit
    AppendBytes(
        caveCode,
        {
            0xC7, 0x81
        }
    );

    AppendUInt32(
        caveCode,
        battleLimit.limitOffset
    );

    AppendUInt32(
        caveCode,
        static_cast<uint32_t>(newLimit)
    );

    // Original check.
    const std::vector<BYTE> limitCheckCode =
        BuildLimitCheckCode(battleLimit);

    caveCode.insert(
        caveCode.end(),
        limitCheckCode.begin(),
        limitCheckCode.end()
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
        return PatchResult::AllocationFailed;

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

        return PatchResult::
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

        return PatchResult::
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

    const PatchResult result =
        ReplaceGameCode(
            targetAddress,
            originalBytes,
            targetPatch
        );

    if (!IsPatchActive(result))
    {
        VirtualFree(
            codeCave,
            0,
            MEM_RELEASE
        );
    }

    return result;
}


// =========================================================
// Log messages
// =========================================================

static std::string DescribeCandidate(
    const LimitCandidate& candidate
)
{
    return
        "limit offset " +
        ToHexString(candidate.limitOffset) +
        ", count offset " +
        ToHexString(candidate.countOffset) +
        ", checks " +
        std::to_string(candidate.checks.size()) +
        ", default limit " +
        (
            candidate.defaultLimitAddress
            ? std::to_string(candidate.defaultLimit)
            : std::string("not identified")
        );
}


static const char* DescribePatchError(
    PatchResult result
)
{
    switch (result)
    {
    case PatchResult::UnexpectedTargetBytes:
        return "the target bytes changed before patching.";

    case PatchResult::AllocationFailed:
        return "could not allocate hook memory.";

    case PatchResult::CaveProtectionFailed:
        return "could not mark the hook memory as executable.";

    case PatchResult::CaveVerificationFailed:
        return "hook code verification failed.";

    case PatchResult::TargetProtectionFailed:
        return "Windows refused access to the target code.";

    case PatchResult::TargetVerificationFailed:
        return "patch verification failed. A rollback to the original bytes was attempted.";

    default:
        return "invalid arguments.";
    }
}


static void LogPatchResult(
    const std::string& patchName,
    PatchResult result
)
{
    if (result == PatchResult::Success)
    {
        WriteLogLine(
            patchName +
            " applied successfully."
        );
    }
    else if (IsPatchActive(result))
    {
        WriteLogLine(
            "WARNING: " +
            patchName +
            " applied, but the original page protection could not be restored."
        );
    }
    else
    {
        WriteLogLine(
            "ERROR: " +
            patchName +
            " not applied: " +
            DescribePatchError(result)
        );
    }
}


// A successful patch does not prove that the game uses the new
// limit. The first real check does, and it also shows whether
// the default limit patch was applied in time.
static void LogFirstLimitCheck(
    int32_t configuredLimit
)
{
    while (g_limitAtFirstCheck == 0)
        Sleep(1000);

    const LONG limitFound = g_limitAtFirstCheck;

    if (limitFound == configuredLimit)
    {
        WriteLogLine(
            "First limit check in game: the limit was already " +
            std::to_string(limitFound) +
            " (set by the default limit patch)."
        );
    }
    else
    {
        WriteLogLine(
            "First limit check in game: the limit was still " +
            std::to_string(limitFound) +
            ". The check hook changed it to " +
            std::to_string(configuredLimit) +
            "."
        );
    }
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

    const std::vector<LimitCandidate> candidates =
        FindLimitCandidates(
            GetReadableRanges(textSection),
            FindFunctionStart
        );

    const LimitCandidate* battleLimit =
        SelectBattleLimit(candidates);

    if (!battleLimit)
    {
        WriteLogLine(
            "ERROR: The battle limit could not be identified with certainty."
        );

        for (const LimitCandidate& candidate : candidates)
        {
            WriteLogLine(
                "Candidate: " +
                DescribeCandidate(candidate)
            );
        }

        WriteLogLine(
            "This game build will not be patched."
        );

        WriteLogLine(
            "No memory was modified."
        );

        return 0;
    }

    WriteLogLine(
        "Battle limit found: " +
        DescribeCandidate(*battleLimit)
    );

    if (battleLimit->defaultLimit >= configuredLimit)
    {
        WriteLogLine(
            "The original limit is not lower than the configured one."
        );

        WriteLogLine(
            "No memory was modified."
        );

        return 0;
    }

    const PatchResult defaultLimitResult =
        PatchDefaultLimit(
            *battleLimit,
            configuredLimit
        );

    LogPatchResult(
        "Default limit patch",
        defaultLimitResult
    );

    size_t hookTargetCount = 0;

    BYTE* hookTarget =
        FindHookTarget(
            *battleLimit,
            hookTargetCount
        );

    bool hookActive = false;

    if (hookTarget)
    {
        const PatchResult hookResult =
            InstallCustomBattleHook(
                hookTarget,
                *battleLimit,
                configuredLimit
            );

        LogPatchResult(
            "Check hook",
            hookResult
        );

        hookActive = IsPatchActive(hookResult);
    }
    else
    {
        WriteLogLine(
            "Check hook skipped: supported checks found " +
            std::to_string(hookTargetCount) +
            ", expected 1."
        );
    }

    if (
        hookActive ||
        IsPatchActive(defaultLimitResult)
        )
    {
        WriteLogLine(
            "The runtime limit will be " +
            std::to_string(configuredLimit) +
            "."
        );
    }
    else
    {
        WriteLogLine(
            "ERROR: No patch was applied. The game keeps its original limit."
        );
    }

    WriteLogLine(
        "Initialization finished."
    );

    if (hookActive)
        LogFirstLimitCheck(configuredLimit);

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