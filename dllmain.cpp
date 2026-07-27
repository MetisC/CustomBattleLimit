#include "pch.h"
#include <windows.h>
#include <Xinput.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <string>
#include <vector>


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
static INIT_ONCE g_xinputInitOnce = INIT_ONCE_STATIC_INIT;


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
    DWORD userIndex,
    XINPUT_STATE* state
)
{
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
    DWORD userIndex,
    XINPUT_VIBRATION* vibration
)
{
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
// Logging
// =========================================================

static void WriteLogLine(
    std::ofstream& log,
    const std::string& message
)
{
    if (!log.is_open())
        return;

    log << message << '\n';
    log.flush();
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
            moduleBase + dosHeader->e_lfanew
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
                sectionHeader[index].Misc.VirtualSize
                );

        if (sectionSize == 0)
            return false;

        result.address =
            moduleBase +
            sectionHeader[index].VirtualAddress;

        result.size = sectionSize;

        return true;
    }

    return false;
}


// =========================================================
// Safe pattern scan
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
            section.address + currentOffset;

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
            (memoryInfo.Protect & PAGE_NOACCESS) != 0 ||
            (memoryInfo.Protect & PAGE_GUARD) != 0;

        if (committed && !inaccessible)
        {
            BYTE* scanStart = currentAddress;

            if (scanStart < section.address)
                scanStart = section.address;

            const size_t regionSize =
                static_cast<size_t>(
                    regionEnd - scanStart
                    );

            if (regionSize >= patternSize)
            {
                const size_t lastOffset =
                    regionSize - patternSize;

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
                            firstMatch = candidate;
                    }
                }
            }
        }

        if (regionEnd <= currentAddress)
            break;

        currentOffset =
            static_cast<size_t>(
                regionEnd - section.address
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
                (value >> (index * 8)) & 0xFF
                )
        );
    }
}


static void AppendAbsoluteJump(
    std::vector<BYTE>& destination,
    const void* destinationAddress
)
{
    // jmp qword ptr [rip+0]
    AppendBytes(
        destination,
        {
            0xFF, 0x25,
            0x00, 0x00, 0x00, 0x00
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
        battleLimit < 51 ||
        battleLimit > 5000
        )
    {
        return HookResult::InvalidArguments;
    }

    // Original instructions:
    //
    // 8B 81 FC 13 00 00    mov eax,[rcx+13FC]
    // 39 41 38             cmp [rcx+38],eax
    // 0F 8C xx xx xx xx    jl originalTarget

    constexpr std::array<BYTE, 11>
        expectedBeginning =
    {
        0x8B, 0x81, 0xFC, 0x13,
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

    // mov dword ptr [rcx+13FC], battleLimit
    AppendBytes(
        caveCode,
        {
            0xC7, 0x81,
            0xFC, 0x13, 0x00, 0x00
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
            (unsignedLimit >> 8) & 0xFF
            )
    );

    caveCode.push_back(
        static_cast<BYTE>(
            (unsignedLimit >> 16) & 0xFF
            )
    );

    caveCode.push_back(
        static_cast<BYTE>(
            (unsignedLimit >> 24) & 0xFF
            )
    );

    // mov eax,[rcx+13FC]
    AppendBytes(
        caveCode,
        {
            0x8B, 0x81,
            0xFC, 0x13, 0x00, 0x00
        }
    );

    // cmp [rcx+38],eax
    AppendBytes(
        caveCode,
        {
            0x39, 0x41, 0x38
        }
    );

    // jge +14
    //
    // If count >= limit, skip the first absolute jump
    // and continue through the original non-create path.
    AppendBytes(
        caveCode,
        {
            0x7D, 0x0E
        }
    );

    // Original JL destination:
    // count < limit, creation is allowed.
    AppendAbsoluteJump(
        caveCode,
        originalBranchTarget
    );

    // Original fall-through:
    // count >= limit.
    AppendAbsoluteJump(
        caveCode,
        returnAddress
    );

    BYTE* codeCave =
        reinterpret_cast<BYTE*>(
            VirtualAlloc(
                nullptr,
                caveCode.size(),
                MEM_COMMIT | MEM_RESERVE,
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

    // The absolute jump occupies 14 bytes.
    // The original block is 15 bytes.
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

    // Recheck immediately before writing.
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
        // Best-effort rollback.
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
    std::ofstream log(
        "CustomBattleLimit.log",
        std::ios::app
    );

    if (!log.is_open())
        return 0;

    WriteLogLine(
        log,
        "----------------------------------------"
    );

    WriteLogLine(
        log,
        "CustomBattleLimit proxy loaded successfully."
    );

    WriteLogLine(
        log,
        "Safety mode: fail-closed."
    );

    constexpr int32_t configuredLimit = 500;

    log << "Configured battle limit: "
        << configuredLimit
        << '\n';

    log.flush();

    HMODULE executableModule =
        GetModuleHandleW(nullptr);

    if (!executableModule)
    {
        WriteLogLine(
            log,
            "ERROR: Could not obtain the main executable module."
        );

        WriteLogLine(
            log,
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
            log,
            "ERROR: Could not locate the executable .text section."
        );

        WriteLogLine(
            log,
            "No memory was modified."
        );

        return 0;
    }

    constexpr std::array<BYTE, 10>
        searchPattern =
    {
        0x8B, 0x81, 0xFC, 0x13,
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

    log << "Pattern matches found: "
        << matchCount
        << '\n';

    log.flush();

    if (
        matchCount != 1 ||
        !match
        )
    {
        WriteLogLine(
            log,
            "ERROR: The supported pattern was not found exactly once."
        );

        WriteLogLine(
            log,
            "This game build will not be patched."
        );

        WriteLogLine(
            log,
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

    log << "Pattern address: 0x"
        << std::hex
        << std::uppercase
        << matchAddress
        << '\n';

    log << "Relative executable offset: 0x"
        << std::hex
        << std::uppercase
        << relativeOffset
        << '\n';

    log << std::dec;
    log.flush();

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
            log,
            "Custom Battle limit hook installed successfully."
        );

        WriteLogLine(
            log,
            "The runtime limit will be set to 500 when the game checks it."
        );
        break;

    case HookResult::InvalidArguments:
        WriteLogLine(
            log,
            "ERROR: Invalid hook arguments."
        );

        WriteLogLine(
            log,
            "No memory was modified."
        );
        break;

    case HookResult::UnexpectedTargetBytes:
        WriteLogLine(
            log,
            "ERROR: The target instruction bytes were not exactly as expected."
        );

        WriteLogLine(
            log,
            "No memory was modified."
        );
        break;

    case HookResult::InvalidBranchInstruction:
        WriteLogLine(
            log,
            "ERROR: The expected conditional branch was not present."
        );

        WriteLogLine(
            log,
            "No memory was modified."
        );
        break;

    case HookResult::AllocationFailed:
        WriteLogLine(
            log,
            "ERROR: Could not allocate executable hook memory."
        );

        WriteLogLine(
            log,
            "No game code was modified."
        );
        break;

    case HookResult::CaveProtectionFailed:
        WriteLogLine(
            log,
            "ERROR: Could not mark the hook memory as executable."
        );

        WriteLogLine(
            log,
            "No game code was modified."
        );
        break;

    case HookResult::TargetProtectionFailed:
        WriteLogLine(
            log,
            "ERROR: Windows refused access to the target code."
        );

        WriteLogLine(
            log,
            "No game code was modified."
        );
        break;

    case HookResult::CaveVerificationFailed:
        WriteLogLine(
            log,
            "ERROR: Hook code verification failed."
        );

        WriteLogLine(
            log,
            "No game code was modified."
        );
        break;

    case HookResult::TargetVerificationFailed:
        WriteLogLine(
            log,
            "ERROR: Target patch verification failed."
        );

        WriteLogLine(
            log,
            "A rollback to the original bytes was attempted."
        );
        break;

    case HookResult::TargetProtectionRestoreFailed:
        WriteLogLine(
            log,
            "WARNING: The hook was installed, but the original page protection could not be restored."
        );
        break;
    }

    if (
        result == HookResult::Success ||
        result ==
        HookResult::TargetProtectionRestoreFailed
        )
    {
        log << "Hook memory address: 0x"
            << std::hex
            << std::uppercase
            << reinterpret_cast<uintptr_t>(
                hookInformation.codeCaveAddress
                )
            << '\n';

        log.flush();
    }

    WriteLogLine(
        log,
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