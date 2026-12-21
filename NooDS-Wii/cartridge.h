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
#include <string>
#include <vector>

#include "defines.h"

extern "C" {
#include <tuxedo/thread.h>
}

class Core;

enum NdsCmdMode { CMD_NONE = 0, CMD_HEADER, CMD_CHIP, CMD_SECURE, CMD_DATA };

class Cartridge {
  public:
    Cartridge(Core *core) : core(core) {}
    virtual ~Cartridge();

    bool setRom(std::string romPath, int romFd = -1, int saveFd = -1, int stateFd = -1, int cheatFd = -1);
    void writeSave();

    void trimRom();
    void resizeSave(int newSize, bool dirty = true);

    int getRomSize()
    {
        return romSize;
    }
    int getSaveSize()
    {
        return saveSize;
    }

  protected:
    Core *core;

    FILE *romFile = nullptr;
    uint8_t *rom = nullptr, *save = nullptr;
    // ROM slots for loadRomSection: card commands fetch small blocks, and one file read per block is slow on an SD
    // card
    static constexpr int kRomSlots = 8;
    static constexpr size_t kRomSlotBytes = 16 * 1024;
    uint8_t *romCache = nullptr;
    size_t romSlotOff[kRomSlots] = {}, romSlotLen[kRomSlots] = {};
    uint32_t romSlotUse[kRomSlots] = {}, romSlotClock = 0;
    int romSize = 0, saveSize = -1;
    bool saveDirty = false;

    std::vector<uint32_t> saveSizes;
    uint32_t romMask = 0;

    virtual bool loadRom();
    void loadRomSection(size_t offset, size_t size);

  private:
    std::string romPath, savePath;
    int romFd = -1, saveFd = -1;
};

class CartridgeNds : public Cartridge {
    friend class ArmPpcJit;
    friend class ArmPpcJit;

  public:
    CartridgeNds(Core *core) : Cartridge(core) {}
    void saveState(FILE *file);
    void loadState(FILE *file);

    void directBoot();
    void wordReady(bool cpu);

    uint16_t readAuxSpiCnt(bool cpu)
    {
        return auxSpiCnt[cpu];
    }
    uint8_t readAuxSpiData(bool cpu)
    {
        return auxSpiData[cpu];
    }
    uint32_t readRomCtrl(bool cpu)
    {
        syncWordReady(cpu);
        return romCtrl[cpu];
    }
    // "Word ready" without a scheduler event: when no DMA channel waits for the cart, the ready bit is derived from
    // the time it is read at. That keeps the event queue (and the JIT block it would end) out of every word poll.
    void armWordReady(bool cpu);
    // Cycle at which the next word of a CPU-polled transfer becomes ready, when that is pending (see armWordReady)
    bool pendingWordAt(bool cpu, uint32_t &at) const
    {
        if (!lazyPending[cpu]) return false;
        at = lazyAt[cpu];
        return true;
    }
    void syncWordReady(bool cpu);
    void materializeWordReady(bool cpu);
    void resetCycles(uint32_t base);
    uint32_t readRomDataIn(bool cpu);

    void writeAuxSpiCnt(bool cpu, uint16_t mask, uint16_t value);
    void writeAuxSpiData(bool cpu, uint8_t value);
    void writeRomCtrl(bool cpu, uint32_t mask, uint32_t value);
    void writeRomCmdOutL(bool cpu, uint32_t mask, uint32_t value);
    void writeRomCmdOutH(bool cpu, uint32_t mask, uint32_t value);

  private:
    uint32_t romCode = 0;
    bool romEncrypted = false;
    NdsCmdMode cmdMode = CMD_NONE;

    uint32_t encTable[0x412] = {};
    uint32_t encCode[3] = {};

    uint32_t romAddrReal[2] = {}, romAddrVirt[2] = {};
    uint16_t blockSize[2] = {}, readCount[2] = {};
    uint32_t wordCycles[2] = {};
    uint32_t lazyAt[2] = {};
    bool lazyPending[2] = {};
    bool encrypted[2] = {};

    uint8_t auxCommand[2] = {};
    uint32_t auxAddress[2] = {};
    uint32_t auxWriteCount[2] = {};

    uint16_t auxSpiCnt[2] = {};
    uint8_t auxSpiData[2] = {};
    uint32_t romCtrl[2] = {};
    uint64_t romCmdOut[2] = {};

    virtual bool loadRom();

    uint64_t encrypt64(uint64_t value);
    uint64_t decrypt64(uint64_t value);
    void initKeycode(int level);
    void applyKeycode();
};

class CartridgeGba : public Cartridge {
  public:
    static constexpr uint32_t GBA_BANK_SHIFT = 18; // 256 KiB per bank across MEM2 + MEM1 (zero arena-boundary waste!)
    static constexpr uint32_t GBA_BANK_SIZE = 1u << GBA_BANK_SHIFT;
    static constexpr uint32_t GBA_BANK_MASK = GBA_BANK_SIZE - 1u;
    static constexpr size_t GBA_MAX_BANKS = 128; // 128 x 256 KiB = full 32 MiB GBA address space

    CartridgeGba(Core *core) : Cartridge(core) {}
    ~CartridgeGba() override;
    void saveState(FILE *file);
    void loadState(FILE *file);

    uint8_t *getRom(uint32_t address);
    bool isEeprom(uint32_t address);

    uint8_t eepromRead();
    void eepromWrite(uint8_t value);

    uint8_t sramRead(uint32_t address);
    void sramWrite(uint32_t address, uint8_t value);

  private:
    uint8_t *gbaBanks[GBA_MAX_BANKS] = {};

    uint8_t eepromCount = 0;
    uint16_t eepromCmd = 0;
    uint64_t eepromData = 0;
    bool eepromDone = false;

    uint8_t flashCmd = 0;
    bool bankSwap = false;
    bool flashErase = false;

    void freeGbaBanks();
    uint8_t readRomByte(size_t offset) const;
    bool findString(std::string string);
    virtual bool loadRom();
};

FORCE_INLINE uint8_t *CartridgeGba::getRom(uint32_t address)
{
    address &= romMask;
    if (address >= (uint32_t)romSize) return nullptr;
    uint8_t *bank = gbaBanks[address >> GBA_BANK_SHIFT];
    return bank ? &bank[address & GBA_BANK_MASK] : nullptr;
}

FORCE_INLINE bool CartridgeGba::isEeprom(uint32_t address)
{
    return (saveSize == -1 || saveSize == 0x200 || saveSize == 0x2000) &&
           (romSize <= 0x1000000 || address >= 0x0DFFFF00);
}
