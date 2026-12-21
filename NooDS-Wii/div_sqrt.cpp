/*
    Copyright (C) 2019-2025 Hydr8gon
    Copyright (C) 2026 radicalten

    This file is part of NooDS-Wii.

    NooDS-Wii is free software: you can redistribute it and/or modify it
    under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    NooDS-Wii is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
    General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with NooDS-Wii. If not, see <https://www.gnu.org/licenses/>.
*/

#include "core.h"

void DivSqrt::saveState(FILE *file)
{
    flushDiv();
    updateSquareRoot();
    if (sqrtDirty && !(sqrtCnt & 0x8000)) {
        sqrtDirty = false;
        squareRoot();
    }
    // Write state data to the file
    fwrite(&divCnt, sizeof(divCnt), 1, file);
    fwrite(&divNumer, sizeof(divNumer), 1, file);
    fwrite(&divDenom, sizeof(divDenom), 1, file);
    fwrite(&divResult, sizeof(divResult), 1, file);
    fwrite(&divRemResult, sizeof(divRemResult), 1, file);
    fwrite(&sqrtCnt, sizeof(sqrtCnt), 1, file);
    fwrite(&sqrtResult, sizeof(sqrtResult), 1, file);
    fwrite(&sqrtParam, sizeof(sqrtParam), 1, file);
    fwrite(&sqrtReadyCycle, sizeof(sqrtReadyCycle), 1, file);
}

void DivSqrt::loadState(FILE *file)
{
    // Read state data from the file
    fread(&divCnt, sizeof(divCnt), 1, file);
    fread(&divNumer, sizeof(divNumer), 1, file);
    fread(&divDenom, sizeof(divDenom), 1, file);
    fread(&divResult, sizeof(divResult), 1, file);
    fread(&divRemResult, sizeof(divRemResult), 1, file);
    fread(&sqrtCnt, sizeof(sqrtCnt), 1, file);
    fread(&sqrtResult, sizeof(sqrtResult), 1, file);
    fread(&sqrtParam, sizeof(sqrtParam), 1, file);
    // Older states have no pending square-root deadline. A clear BUSY bit
    // makes the default deadline irrelevant in that case.
    sqrtReadyCycle = 0;
    fread(&sqrtReadyCycle, sizeof(sqrtReadyCycle), 1, file);
    if (!(sqrtCnt & 0x8000)) sqrtReadyCycle = 0;
    divDirty = false;
    sqrtDirty = (sqrtCnt & 0x8000) != 0;
}

void DivSqrt::divide()
{
    divDirty = false;
    // Set the division by zero bit based on the full 64-bit denominator, even in 32-bit mode
    divDenom ? (divCnt &= ~BIT(14)) : (divCnt |= BIT(14));

    // Calculate the division result and remainder
    switch (divCnt & 0x3) { // Division mode
    case 0: {               // 32-bit / 32-bit
        int32_t n = (int32_t)divNumer, d = (int32_t)divDenom;
        if (n == INT32_MIN && d == -1) { // Overflow
            divResult = n ^ (0xFFFFFFFFULL << 32);
            divRemResult = 0;
        } else if (d != 0) {
            int32_t q = n / d;
            divResult = q;
            divRemResult = n - q * d;
        } else { // Division by 0
            divResult = ((n < 0) ? 1 : -1) ^ (0xFFFFFFFFULL << 32);
            divRemResult = n;
        }
        break;
    }

    case 1:
    case 3: { // 64-bit / 32-bit
        int32_t d = (int32_t)divDenom;
        if (divNumer == INT64_MIN && d == -1) { // Overflow
            divResult = divNumer;
            divRemResult = 0;
        } else if (d != 0) {
            if (divNumer == (int64_t)(int32_t)divNumer && !((int32_t)divNumer == INT32_MIN && d == -1)) {
                int32_t n = (int32_t)divNumer;
                int32_t q = n / d;
                divResult = q;
                divRemResult = n - q * d;
            } else {
                int64_t q = divNumer / d;
                divResult = q;
                divRemResult = divNumer - q * d;
            }
        } else { // Division by 0
            divResult = (divNumer < 0) ? 1 : -1;
            divRemResult = divNumer;
        }
        break;
    }

    case 2:                                            // 64-bit / 64-bit
        if (divNumer == INT64_MIN && divDenom == -1) { // Overflow
            divResult = divNumer;
            divRemResult = 0;
        } else if (divDenom != 0) {
            if (divNumer == (int64_t)(int32_t)divNumer && divDenom == (int64_t)(int32_t)divDenom &&
                !((int32_t)divNumer == INT32_MIN && (int32_t)divDenom == -1)) {
                int32_t n = (int32_t)divNumer, d = (int32_t)divDenom;
                int32_t q = n / d;
                divResult = q;
                divRemResult = n - q * d;
            } else {
                int64_t q = divNumer / divDenom;
                divResult = q;
                divRemResult = divNumer - q * divDenom;
            }
        } else { // Division by 0
            divResult = (divNumer < 0) ? 1 : -1;
            divRemResult = divNumer;
        }
        break;
    }
}

void DivSqrt::squareRoot()
{
    uint64_t input = (sqrtCnt & 0x1) ? sqrtParam : (uint32_t)sqrtParam;
    if (input <= 0xFFFFFFFFULL) {
        uint32_t in32 = (uint32_t)input;
        if (in32 == 0) {
            sqrtResult = 0;
            return;
        }
        uint32_t bit = 1u << ((31 - __builtin_clz(in32)) & ~1);
        uint32_t result = 0;
        while (bit != 0) {
            uint32_t sum = result + bit;
            result >>= 1;
            if (in32 >= sum) {
                in32 -= sum;
                result += bit;
            }
            bit >>= 2;
        }
        sqrtResult = result;
        return;
    }
    uint64_t bit = 1ULL << ((63 - __builtin_clzll(input)) & ~1);
    uint64_t result = 0;
    while (bit != 0) {
        uint64_t sum = result + bit;
        result >>= 1;
        if (input >= sum) {
            input -= sum;
            result += bit;
        }
        bit >>= 2;
    }
    sqrtResult = (uint32_t)result;
}

void DivSqrt::updateSquareRoot()
{
    if ((sqrtCnt & 0x8000) && (int32_t)(core->globalCycles - sqrtReadyCycle) >= 0) {
        sqrtCnt &= (uint16_t)~0x8000;
    }
}

void DivSqrt::scheduleSquareRoot()
{
    sqrtCnt |= 0x8000;
    sqrtDirty = true;
    sqrtReadyCycle = core->globalCycles + 26;
}

uint16_t DivSqrt::readSqrtCnt()
{
    updateSquareRoot();
    return sqrtCnt;
}

uint32_t DivSqrt::readSqrtResult()
{
    updateSquareRoot();
    if (sqrtDirty && !(sqrtCnt & 0x8000)) {
        sqrtDirty = false;
        squareRoot();
    }
    return sqrtResult;
}

void DivSqrt::resetCycles(uint32_t elapsedCycles)
{
    updateSquareRoot();
    if (sqrtCnt & 0x8000) sqrtReadyCycle -= elapsedCycles;
}

void DivSqrt::writeDivCnt(uint16_t mask, uint16_t value)
{
    // Write to the DIVCNT register and update the division result
    mask &= 0x0003;
    divCnt = (divCnt & ~mask) | (value & mask);
    divDirty = true;
}

void DivSqrt::writeDivNumerL(uint32_t mask, uint32_t value)
{
    // Write to the DIVNUMER register and update the division result
    divNumer = (divNumer & ~((uint64_t)mask)) | (value & mask);
    divDirty = true;
}

void DivSqrt::writeDivNumerH(uint32_t mask, uint32_t value)
{
    // Write to the DIVNUMER register and update the division result
    divNumer = (divNumer & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32);
    divDirty = true;
}

void DivSqrt::writeDivDenomL(uint32_t mask, uint32_t value)
{
    // Write to the DIVDENOM register and update the division result
    divDenom = (divDenom & ~((uint64_t)mask)) | (value & mask);
    divDirty = true;
}

void DivSqrt::writeDivDenomH(uint32_t mask, uint32_t value)
{
    // Write to the DIVDENOM register and update the division result
    divDenom = (divDenom & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32);
    divDirty = true;
}

void DivSqrt::writeSqrtCnt(uint16_t mask, uint16_t value)
{
    // Control/input writes restart the hardware calculation; BUSY clears 26
    // ARM9 cycles after the last write, when the integer result is committed.
    updateSquareRoot();
    mask &= 0x0001;
    sqrtCnt = (sqrtCnt & ~mask) | (value & mask);
    scheduleSquareRoot();
}

void DivSqrt::writeSqrtParamL(uint32_t mask, uint32_t value)
{
    // Write to the square-root parameter and restart the calculation.
    updateSquareRoot();
    sqrtParam = (sqrtParam & ~((uint64_t)mask)) | (value & mask);
    scheduleSquareRoot();
}

void DivSqrt::writeSqrtParamH(uint32_t mask, uint32_t value)
{
    // Write to the square-root parameter and restart the calculation.
    updateSquareRoot();
    sqrtParam = (sqrtParam & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32);
    scheduleSquareRoot();
}
