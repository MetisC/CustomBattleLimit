#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>


// =========================================================
// Battle limit detector
//
// Finds where the running game build stores the Custom Battle
// limit. Game updates keep moving that field inside its object
// (0x13FC, 0x1414, 0x1424...), so nothing here depends on a
// fixed address or offset. Two independent clues must agree:
//
// 1. Checks. Several places compare the number of saved
//    battles with the limit, both read from the same object:
//
//        mov eax,[rcx+limit]
//        cmp [rcx+count],eax
//
// 2. Default limit. The constructor of that object stores the
//    original value:
//
//        mov dword ptr [rdi+limit],50
//
// This code does not depend on Windows, so it can also be run
// against a game executable on disk.
// =========================================================

struct CodeRange
{
    const uint8_t* begin = nullptr;
    const uint8_t* end = nullptr;
};


struct LimitCandidate
{
    uint32_t countOffset = 0;
    uint32_t limitOffset = 0;

    // Address of the mov instruction of every check.
    std::vector<const uint8_t*> checks;

    // Address of the 32-bit value stored by the constructor.
    // Null if it could not be identified with certainty.
    const uint8_t* defaultLimitAddress = nullptr;
    int32_t defaultLimit = 0;
};


// Returns the first byte of the function that contains the
// address, or null if it is unknown.
using FindFunctionStartFn =
const uint8_t* (*)(const uint8_t* address);


// Returns every pair of fields compared like a battle limit.
std::vector<LimitCandidate> FindLimitCandidates(
    const std::vector<CodeRange>& codeRanges,
    FindFunctionStartFn findFunctionStart
);


// Returns the candidate confirmed by both clues, or null if
// there is none or more than one.
const LimitCandidate* SelectBattleLimit(
    const std::vector<LimitCandidate>& candidates
);
