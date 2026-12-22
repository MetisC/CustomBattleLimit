#include "LimitDetector.h"

#include <cstring>


// =========================================================
// Detection rules
// =========================================================

// Limit used by every game build seen so far.
constexpr int32_t KNOWN_DEFAULT_LIMIT = 50;
constexpr int32_t HIGHEST_DEFAULT_LIMIT = 5000;

// The limit sits deep inside a large object. Smaller offsets
// are shared by hundreds of unrelated types.
constexpr uint32_t LOWEST_LIMIT_OFFSET = 0x400;
constexpr uint32_t HIGHEST_LIMIT_OFFSET = 0xFFFF;

// A single check could be a coincidence.
constexpr size_t REQUIRED_CHECKS = 2;

// Bytes that can be read safely from any scanned position.
// Covers a whole check, including the jump that follows it.
constexpr size_t LONGEST_SEQUENCE = 16;


// =========================================================
// Instruction decoding
// =========================================================

// Instruction with a [register+displacement] operand.
struct MemoryInstruction
{
    uint8_t otherRegister = 0;
    uint8_t baseRegister = 0;

    uint32_t displacement = 0;
    bool hasLongDisplacement = false;

    // Opcode, ModRM and displacement.
    size_t length = 0;
};


static uint32_t ReadUInt32(
    const uint8_t* address
)
{
    uint32_t value = 0;

    std::memcpy(
        &value,
        address,
        sizeof(value)
    );

    return value;
}


static bool IsRexPrefix(uint8_t value)
{
    return (value & 0xF0) == 0x40;
}


static bool IsRex64Bit(uint8_t rexPrefix)
{
    return (rexPrefix & 0x08) != 0;
}


// The byte before an opcode may also be the end of the previous
// instruction. Reading it as a prefix is still safe: the
// registers stop matching and the sequence is discarded.
static uint8_t GetPrecedingRexPrefix(
    const uint8_t* opcode,
    const uint8_t* codeBegin
)
{
    if (
        opcode == codeBegin ||
        !IsRexPrefix(opcode[-1])
        )
    {
        return 0;
    }

    return opcode[-1];
}


static bool DecodeMemoryInstruction(
    const uint8_t* opcode,
    uint8_t rexPrefix,
    MemoryInstruction& result
)
{
    result = {};

    const uint8_t modRM = opcode[1];
    const uint8_t mode = modRM >> 6;
    const uint8_t base = modRM & 0x07;

    // Base 4 means a more complex operand with an index.
    if (
        (mode != 1 && mode != 2) ||
        base == 4
        )
    {
        return false;
    }

    result.otherRegister =
        static_cast<uint8_t>(
            ((modRM >> 3) & 0x07) |
            ((rexPrefix & 0x04) << 1)
            );

    result.baseRegister =
        static_cast<uint8_t>(
            base |
            ((rexPrefix & 0x01) << 3)
            );

    if (mode == 2)
    {
        result.hasLongDisplacement = true;
        result.displacement = ReadUInt32(opcode + 2);
        result.length = 6;
    }
    else
    {
        result.displacement =
            static_cast<uint32_t>(
                static_cast<int8_t>(opcode[2])
                );

        result.length = 3;
    }

    return true;
}


static bool IsLimitOffset(uint32_t offset)
{
    return
        offset >= LOWEST_LIMIT_OFFSET &&
        offset <= HIGHEST_LIMIT_OFFSET &&
        offset % 4 == 0;
}


// =========================================================
// Clue 1: checks between the battle count and the limit
// =========================================================

// Accepts any register and any order of the two fields:
//
//     mov r32,[base+first]
//     cmp [base+second],r32    or    cmp r32,[base+second]
static bool ReadLimitCheck(
    const uint8_t* opcode,
    const uint8_t* codeBegin,
    uint32_t& countOffset,
    uint32_t& limitOffset
)
{
    const uint8_t loadPrefix =
        GetPrecedingRexPrefix(opcode, codeBegin);

    MemoryInstruction load;

    if (
        IsRex64Bit(loadPrefix) ||
        !DecodeMemoryInstruction(
            opcode,
            loadPrefix,
            load
        )
        )
    {
        return false;
    }

    const uint8_t* compareOpcode =
        opcode + load.length;

    uint8_t comparePrefix = 0;

    if (IsRexPrefix(*compareOpcode))
    {
        comparePrefix = *compareOpcode;
        ++compareOpcode;
    }

    MemoryInstruction compare;

    if (
        (*compareOpcode != 0x39 &&
            *compareOpcode != 0x3B) ||
        IsRex64Bit(comparePrefix) ||
        !DecodeMemoryInstruction(
            compareOpcode,
            comparePrefix,
            compare
        )
        )
    {
        return false;
    }

    if (
        load.otherRegister != compare.otherRegister ||
        load.baseRegister != compare.baseRegister ||
        load.otherRegister == load.baseRegister ||
        load.hasLongDisplacement ==
        compare.hasLongDisplacement
        )
    {
        return false;
    }

    // The count is one of the first fields of the object, so
    // it is the one with the short displacement.
    if (load.hasLongDisplacement)
    {
        limitOffset = load.displacement;
        countOffset = compare.displacement;
    }
    else
    {
        limitOffset = compare.displacement;
        countOffset = load.displacement;
    }

    return
        IsLimitOffset(limitOffset) &&
        countOffset < 0x80 &&
        countOffset % 4 == 0;
}


static void AddLimitCheck(
    std::vector<LimitCandidate>& candidates,
    const uint8_t* address,
    uint32_t countOffset,
    uint32_t limitOffset
)
{
    for (LimitCandidate& candidate : candidates)
    {
        if (
            candidate.countOffset == countOffset &&
            candidate.limitOffset == limitOffset
            )
        {
            candidate.checks.push_back(address);
            return;
        }
    }

    LimitCandidate candidate;
    candidate.countOffset = countOffset;
    candidate.limitOffset = limitOffset;
    candidate.checks.push_back(address);

    candidates.push_back(candidate);
}


// =========================================================
// Clue 2: default limit stored by the constructor
// =========================================================

// mov dword ptr [base+offset],value
struct ConstantWrite
{
    const uint8_t* address = nullptr;
    uint8_t baseRegister = 0;
    uint32_t offset = 0;
    int32_t value = 0;
};


// A game update could raise the original limit. It would still
// be a round number, unlike most unrelated constants.
static bool IsPlausibleDefaultLimit(int32_t value)
{
    return
        value >= KNOWN_DEFAULT_LIMIT &&
        value <= HIGHEST_DEFAULT_LIMIT &&
        value % 10 == 0;
}


static bool ReadConstantWrite(
    const uint8_t* opcode,
    const uint8_t* codeBegin,
    ConstantWrite& result
)
{
    MemoryInstruction write;

    if (
        !DecodeMemoryInstruction(
            opcode,
            GetPrecedingRexPrefix(opcode, codeBegin),
            write
        ) ||
        (write.otherRegister & 0x07) != 0 ||
        !write.hasLongDisplacement ||
        !IsLimitOffset(write.displacement)
        )
    {
        return false;
    }

    result.address = opcode;
    result.baseRegister = write.baseRegister;
    result.offset = write.displacement;

    result.value =
        static_cast<int32_t>(
            ReadUInt32(opcode + write.length)
            );

    return IsPlausibleDefaultLimit(result.value);
}


// A constructor that sets the limit also sets the battle count
// of the same object, earlier in the same function.
static bool IsCountInitializedBefore(
    const ConstantWrite& write,
    uint32_t countOffset,
    FindFunctionStartFn findFunctionStart
)
{
    const uint8_t* functionStart =
        findFunctionStart(write.address);

    if (!functionStart)
        return false;

    for (
        const uint8_t* opcode = functionStart;
        opcode + 3 <= write.address;
        ++opcode
        )
    {
        // mov [base+offset],register
        // mov [base+offset],value
        if (*opcode != 0x89 && *opcode != 0xC7)
            continue;

        MemoryInstruction instruction;

        if (
            DecodeMemoryInstruction(
                opcode,
                GetPrecedingRexPrefix(
                    opcode,
                    functionStart
                ),
                instruction
            ) &&
            instruction.baseRegister ==
            write.baseRegister &&
            instruction.displacement == countOffset
            )
        {
            return true;
        }
    }

    return false;
}


// Unrelated types often store some constant at the same offset,
// so a write only counts if it stores the known limit or belongs
// to the object that holds the battle count. The write with more
// evidence wins, and a tie means there is no certainty.
static void FindDefaultLimit(
    LimitCandidate& candidate,
    const std::vector<ConstantWrite>& writes,
    FindFunctionStartFn findFunctionStart
)
{
    int bestEvidence = 0;

    for (const ConstantWrite& write : writes)
    {
        if (write.offset != candidate.limitOffset)
            continue;

        int evidence = 0;

        if (write.value == KNOWN_DEFAULT_LIMIT)
            ++evidence;

        if (
            IsCountInitializedBefore(
                write,
                candidate.countOffset,
                findFunctionStart
            )
            )
        {
            ++evidence;
        }

        if (evidence == 0 || evidence < bestEvidence)
            continue;

        if (evidence == bestEvidence)
        {
            candidate.defaultLimitAddress = nullptr;
            candidate.defaultLimit = 0;
            continue;
        }

        bestEvidence = evidence;

        // The value follows opcode, ModRM and displacement.
        candidate.defaultLimitAddress =
            write.address + 6;

        candidate.defaultLimit = write.value;
    }
}


// =========================================================
// Detection
// =========================================================

std::vector<LimitCandidate> FindLimitCandidates(
    const std::vector<CodeRange>& codeRanges,
    FindFunctionStartFn findFunctionStart
)
{
    std::vector<LimitCandidate> candidates;
    std::vector<ConstantWrite> writes;

    for (const CodeRange& range : codeRanges)
    {
        for (
            const uint8_t* opcode = range.begin;
            static_cast<size_t>(
                range.end - opcode
                ) >= LONGEST_SEQUENCE;
            ++opcode
            )
        {
            if (*opcode == 0x8B)
            {
                uint32_t countOffset = 0;
                uint32_t limitOffset = 0;

                if (
                    ReadLimitCheck(
                        opcode,
                        range.begin,
                        countOffset,
                        limitOffset
                    )
                    )
                {
                    AddLimitCheck(
                        candidates,
                        opcode,
                        countOffset,
                        limitOffset
                    );
                }
            }
            else if (*opcode == 0xC7)
            {
                ConstantWrite write;

                if (
                    ReadConstantWrite(
                        opcode,
                        range.begin,
                        write
                    )
                    )
                {
                    writes.push_back(write);
                }
            }
        }
    }

    for (LimitCandidate& candidate : candidates)
    {
        FindDefaultLimit(
            candidate,
            writes,
            findFunctionStart
        );
    }

    return candidates;
}


const LimitCandidate* SelectBattleLimit(
    const std::vector<LimitCandidate>& candidates
)
{
    const LimitCandidate* selected = nullptr;

    for (const LimitCandidate& candidate : candidates)
    {
        if (
            candidate.checks.size() < REQUIRED_CHECKS ||
            !candidate.defaultLimitAddress
            )
        {
            continue;
        }

        if (selected)
            return nullptr;

        selected = &candidate;
    }

    return selected;
}
