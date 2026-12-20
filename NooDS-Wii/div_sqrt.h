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

#pragma once

#include <cstdint>
#include <cstdio>

class Core;

class DivSqrt {
    friend class ArmPpcJit;

  public:
    DivSqrt(Core *core) : core(core) {}
    void saveState(FILE *file);
    void loadState(FILE *file);

    uint16_t readDivCnt()
    {
        flushDiv();
        return divCnt;
    }
    uint32_t readDivNumerL()
    {
        return divNumer;
    }
    uint32_t readDivNumerH()
    {
        return divNumer >> 32;
    }
    uint32_t readDivDenomL()
    {
        return divDenom;
    }
    uint32_t readDivDenomH()
    {
        return divDenom >> 32;
    }
    uint32_t readDivResultL()
    {
        flushDiv();
        return divResult;
    }
    uint32_t readDivResultH()
    {
        flushDiv();
        return divResult >> 32;
    }
    uint32_t readDivRemResultL()
    {
        flushDiv();
        return divRemResult;
    }
    uint32_t readDivRemResultH()
    {
        flushDiv();
        return divRemResult >> 32;
    }
    uint16_t readSqrtCnt();
    uint32_t readSqrtResult();
    uint32_t readSqrtParamL()
    {
        return sqrtParam;
    }
    uint32_t readSqrtParamH()
    {
        return sqrtParam >> 32;
    }

    void writeDivCnt(uint16_t mask, uint16_t value);
    void writeDivNumerL(uint32_t mask, uint32_t value);
    void writeDivNumerH(uint32_t mask, uint32_t value);
    void writeDivDenomL(uint32_t mask, uint32_t value);
    void writeDivDenomH(uint32_t mask, uint32_t value);
    void writeSqrtCnt(uint16_t mask, uint16_t value);
    void writeSqrtParamL(uint32_t mask, uint32_t value);
    void writeSqrtParamH(uint32_t mask, uint32_t value);
    void resetCycles(uint32_t elapsedCycles);
    void readDivInputs(uint32_t &nL, uint32_t &nH, uint32_t &dL, uint32_t &dH) const
    {
        nL = (uint32_t)divNumer;
        nH = (uint32_t)(divNumer >> 32);
        dL = (uint32_t)divDenom;
        dH = (uint32_t)(divDenom >> 32);
    }
    void writeDivInputs(uint32_t nL, uint32_t nH, uint32_t dL, uint32_t dH)
    {
        divNumer = (int64_t)((uint64_t)nL | ((uint64_t)nH << 32));
        divDenom = (int64_t)((uint64_t)dL | ((uint64_t)dH << 32));
        divDirty = true;
    }
    void readSqrtInputs(uint32_t &pL, uint32_t &pH) const
    {
        pL = (uint32_t)sqrtParam;
        pH = (uint32_t)(sqrtParam >> 32);
    }
    void writeSqrtInputs(uint32_t pL, uint32_t pH)
    {
        updateSquareRoot();
        sqrtParam = (uint64_t)pL | ((uint64_t)pH << 32);
        scheduleSquareRoot();
    }

  private:
    Core *core;

    uint16_t divCnt = 0;
    int64_t divNumer = 0;
    int64_t divDenom = 0;
    int64_t divResult = 0;
    int64_t divRemResult = 0;

    uint16_t sqrtCnt = 0;
    uint32_t sqrtResult = 0;
    uint64_t sqrtParam = 0;
    uint32_t sqrtReadyCycle = 0;
    bool divDirty = false;
    bool sqrtDirty = false;

    inline void flushDiv()
    {
        if (divDirty) divide();
    }
    void divide();
    void squareRoot();
    void updateSquareRoot();
    void scheduleSquareRoot();
};
