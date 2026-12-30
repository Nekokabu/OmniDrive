#include "defs.h"
#include "mmio.h"

void WriteDiscStructMemByte(DWORD offset, BYTE value) {
    DWORD offset_ = memoryStart + discStructOffset + offset;
    *(BYTE*)offset_ = value;
}

BYTE IsReadCommand() {
    return (cdb[0] == 0x28 || cdb[0] == 0xA8 || cdb[0] == 0xB9 || cdb[0] == 0xBE || cdb[0] == 0xC0);
}

DWORD SetBDCharacteristicsHook() {
    if (*(DWORD*)(memoryStart + BDDIOffset) == 0) {
        // most likely Wii U disc, add DI PSN values
        // max PSN
      //*(BYTE*)(memoryStart + BDDIOffset + 0x14) = 0x00;
        *(BYTE*)(memoryStart + BDDIOffset + 0x15) = 0xCA;
        *(BYTE*)(memoryStart + BDDIOffset + 0x16) = 0x73;
        *(BYTE*)(memoryStart + BDDIOffset + 0x17) = 0xFF;
        // start PSN
      //*(BYTE*)(memoryStart + BDDIOffset + 0x18) = 0x00;
        *(BYTE*)(memoryStart + BDDIOffset + 0x19) = 0x10;
      //*(BYTE*)(memoryStart + BDDIOffset + 0x1a) = 0x00;
      //*(BYTE*)(memoryStart + BDDIOffset + 0x1b) = 0000;
        // end PSN
      //*(BYTE*)(memoryStart + BDDIOffset + 0x1c) = 0x00;
        *(BYTE*)(memoryStart + BDDIOffset + 0x1d) = 0xCA;
        *(BYTE*)(memoryStart + BDDIOffset + 0x1e) = 0x74;
      //*(BYTE*)(memoryStart + BDDIOffset + 0x1f) = 0x00;
    }

    return SetBDCharacteristics();
}

void SetErrorModeHook(DWORD discType, DWORD mask, DWORD mode) {
    // check for raw read bit
    if (cdb[1] & 0x80) 
    {
        if (discType == 2)
            // DVD
            mode &= ~0x01;
        else if (discType == 3) {
            // BD
            mode &= ~0x06;
        }
    }
    SetErrorMode(discType, mask, mode);
}

void ChangeDiscRWModeHook(DWORD mode) {
    ChangeDiscRWMode(mode);
    
    // check for raw read bit and descramble flag
    if ((cdb[1] & 0x80) && !(cdb[1] & 0x10)) {
        // disable descrambling
        SCRAMBLE_REGISTER_UNK1 &= ~0x08;
        SCRAMBLE_REGISTER_UNK2 &= ~0x04;
    }
    else {
        SCRAMBLE_REGISTER_UNK1 |= 0x08;
        SCRAMBLE_REGISTER_UNK2 |= 0x04;
    }
}

void EnableXGD() {
    // check DMI to see if first byte is 1 or 2
    BYTE dmiIndicator = ReadDiscStructMemDWORD(0x5800) >> 24;
    if (dmiIndicator != 1 && dmiIndicator != 2)
        return;

    seekLayer = 1;
    startAddress = 0xFD0210;

    DWORD retryCount = 0;
    while (!ReadDiscData(8, 0x10)) {
        retryCount++;
        startAddress += 0x40;
        if (retryCount > 4)
            return;
    }

    CopySectorToDiscStructMem(0x6800, 0xE);
    BYTE discIdentifier = ReadDiscStructMemDWORD(0x6800) >> 24;

    // check disc identifier to make sure sector is the security sector
    if (discIdentifier != 0xD1 && discIdentifier != 0xE1)
        return;

    layer0End = ReadDiscStructMemDWORD(0x680C);
    lastSector = ReadDiscStructMemDWORD(0x5008) | 0xFF000000;
    lastSector += 2 * (layer0End + 1);

    DWORD discSize = (lastSector + 1) - 0x30000;

    WriteDiscStructMemByte((TocOffset + 0xF), (discSize & 0xFF0000) >> 16);
    WriteDiscStructMemByte((TocOffset + 0x10), (discSize & 0xFF00) >> 8);
    WriteDiscStructMemByte((TocOffset + 0x11), discSize & 0xFF);
}

DWORD DVDMinusReadCheckHook() {
    /* ARMIPS BUG WORKAROUND */
    asm("nop");
    
    DWORD ret = DVDMinusReadCheck();

    // force read if using READ DISC RAW
    if (!ret && cdb[0] == 0xC0)
        ret = 1;

    return ret;
}

DWORD ReadDVDTOCHook(DWORD unk) {
    // patch compressed code in memory at runtime
    *DVDCharacteristicsPatchPtr = 0x19;
    *DVDTOCReadPatchPtr = 0x01;

    // SACDs have no start/end PSN in the control data, so skip these checks for DVD-ROM
    BYTE isDVDROM = (mediaType & 0xF0) == 0x40;
    *DVDStartPSNPatchPtr = isDVDROM ? 0xE0 : 0xD0; // beq -> b
    *DVDEndPSNPatchPtr = isDVDROM ? 0xE0 : 0xD2; // bcs -> b

    DWORD ret = ReadDVDTOC(unk);

    DWORD startPSN = ReadDiscStructMemDWORD(0x5004);
    if (ret && isDVDROM && startPSN != 0x30000 && startPSN != 0x31000) {
        // most likely SACD, add PFI of a full single layer DVD-ROM
        for (DWORD i = 0x5000; i < 0x5800; i++)
            WriteDiscStructMemByte(i, 0x00);
        WriteDiscStructMemByte(0x5000, 0x01);
        WriteDiscStructMemByte(0x5001, 0x02);
        WriteDiscStructMemByte(0x5002, 0x01);
        WriteDiscStructMemByte(0x5005, 0x03);
        WriteDiscStructMemByte(0x5009, 0x26);
        WriteDiscStructMemByte(0x500A, 0x05);
        WriteDiscStructMemByte(0x500B, 0x3F);
        lastSector = 0x26053F;
        layer0End = 0x26053F;
    }

    if ((DiscIsMultiLayer()) && !isDiscPTP)
        EnableXGD();

    // If Nintendo Disc, enable BCA
    if ((ReadDiscStructMemDWORD(0x5000) >> 24) == 0xFF)
        WriteDiscStructMemByte(0x5010, 0x80);

    return ret;
}

void BDReadCmdHook() {
    if (*(DWORD*)(memoryStart + BDDIOffset) == 0) {
        ReturnSense(0x05, 0x30, 0x02); // CANNOT READ MEDIUM - INCOMPATIBLE FORMAT
        return;
    }

    cdb[1] &= 8; // make sure only FUA bit can be set

    BDReadCmd();
}

void DVDReadCmdHook() {
    if ((ReadDiscStructMemDWORD(0x5000) >> 24) == 0xFF) {
        ReturnSense(0x05, 0x30, 0x02); // CANNOT READ MEDIUM - INCOMPATIBLE FORMAT
        return;
    }

    cdb[1] &= 8; // make sure only FUA bit can be set

    DVDReadCmd();
}

void ReadBDRaw() {
    cdb[0] = 0xA8; // spoof command to READ(12)
    cdb[1] |= 0x80; // set unused bit to indicate raw read

    // CD specific
    if (cdb[10]) {
        ReturnSense(0x05, 0x24, 0x00); // INVALID FIELD IN CDB
        return;
    }
    
    startAddress = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | (cdb[5]);
    transferLength = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | (cdb[9]);

    if (!(cdb[1] & 0x04)) {
        // if not using raw addressing
        startAddress += 0x100000;
    }
    else {
        // drive expects LBA+0x100000 rather than PSN, so correct for this
        if (DiscIsTripleLayer()) {
            if (startAddress >= (0xBFFFFFF - layer2End))
                startAddress = startAddress + (2 * layer2End) - 0xBFFFFFE;
            else if (startAddress >= (0x7FFFFFF - layer1End))
                startAddress = startAddress + (2 * layer1End) - 0x7FFFFFE;
            else if (startAddress >= (0x3FFFFFF - layer0End))
                startAddress = startAddress + (2 * layer0End) - 0x3FFFFFE;
        }
        else if (DiscIsMultiLayer()) {
            if (startAddress >= (0x1FFFFFF - layer0End))
                startAddress = startAddress + (2 * layer0End) - 0x1FFFFFE;
        }
    }

    DISC_SECTOR_REGISTER = 0xF8; // return full sector

    ReadBDData(cdb[1] & 0x08);
}

void ReadDVDRaw() {
    cdb[0] = 0xA8; // spoof command to READ(12)
    cdb[1] |= 0x80; // set unused bit to indicate raw read

    // CD specific
    if (cdb[10]) {
        ReturnSense(0x05, 0x24, 0x00); // INVALID FIELD IN CDB
        return;
    }

    startAddress = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | (cdb[5]);
    transferLength = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | (cdb[9]);

    if(!(cdb[1] & 0x04)) {
        // if not using raw addressing
        if (DiscIsDVDRAM())
            startAddress += 0x31000;
        else
            startAddress += 0x30000;
    }

    if((cdb[1] & 0x04)) {
        // if using raw addressing
        if (!isDiscPTP && (DiscIsMultiLayer()) && (startAddress & 0x800000))
            startAddress = startAddress - ~layer0End + layer0End + 1;
    }

    DVDCheckLayer(2);

    DISC_SECTOR_REGISTER = 0x98; // return full sector

    if (DiscIsDVDRAM())
        ReadDVDRAMData(cdb[1] & 0x08);
    else
        ReadDVDData(cdb[1] & 0x08);
}

void ReadCDRaw() {
    // CD does not support descrambling
    if (cdb[1] & 0x10) {
        ReturnSense(0x05, 0x24, 0x00); // INVALID FIELD IN CDB
        return;
    }

    startAddress = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | (cdb[5]);
    transferLength = (cdb[6] << 24) | (cdb[7] << 16) | (cdb[8] << 8) | (cdb[9]);
    
    if (!(cdb[1] & 0x04))
        // if not using raw addressing
        startAddress += 150;
    else
        startAddress = MSFtoLBA(startAddress);

    if (cdb[1] & 0x08)
        forceUnitAccess = 0xFF;

    DISC_SECTOR_REGISTER = 0x10; // user data, required for reading as raw

    BYTE subChannels = cdb[10] & 0b11;
    if (subChannels == 0x02)
        SetCDType(0, 1); // Audio with SubQ only
    else
        SetCDType(0, 0); // Audio

    if (subChannels) {
        DISC_SECTOR_REGISTER |= 0x01; // enable subs
    }
    
    if (cdb[10] & 0x04) {
        DISC_SECTOR_REGISTER |= 0x02; // enable C2
    };
    
    ReadCDDA();
} 

BYTE DiscIsHybrid() {
    if (DiscIdHasFocus) // focus is at DVD depth, but the CD signal is higher
        return DiscIdPtr[2] && DiscIdPtr[5] > DiscIdPtr[4] && DiscIdPtr[8] < 0x60 && DiscIdPtr[15] >= 0x0C && DiscIdPtr[15] <= 0x25;

    if (DiscIdPtr[1] != 1)
        return 0;

    // drive sometimes misses the CD layer, so also check for a low DVD signal
    return (DiscIdPtr[2] && DiscIdPtr[5] > DiscIdPtr[4]) || (DiscIdPtr[4] >= 0x20 && DiscIdPtr[4] < 0x38 && DiscIdPtr[7] < 0x90);
}

DWORD LoadDiscHook() {
    DWORD ret = 0;

    // hybrid discs alternate between SACD and CD, if one fails to load try the other
    for (int i = 0; i < 2 && !ret; i++) {
        BYTE layer = ReadDiscStructMemDWORD(NextLayerOffset) >> 24;
        if (SWITCHING_LAYER())
            layer = (cdb[1] & 0x01) ? LAYER_DVD : LAYER_CD;
        else if (layer != LAYER_CD)
            layer = LAYER_DVD;

        WriteDiscStructMemByte(CurrentLayerOffset, layer);
        WriteDiscStructMemByte(HybridFoundOffset, 0x00);

        ret = LoadDisc();

        if (!(ReadDiscStructMemDWORD(HybridFoundOffset) >> 24))
            break;

        WriteDiscStructMemByte(NextLayerOffset, layer == LAYER_CD ? LAYER_DVD : LAYER_CD);
    }

    return ret;
}

void DecideDiscTypeHook() {
    BYTE saved[16];
    BYTE isHybrid = DiscIsHybrid();

    for (int i = 0; i < 16; i++)
        saved[i] = DiscIdPtr[i];

    if (isHybrid)
        WriteDiscStructMemByte(HybridFoundOffset, 0x01);

    // only show the wanted layer
    if (isHybrid || SWITCHING_LAYER()) {
        BYTE isCD = (ReadDiscStructMemDWORD(CurrentLayerOffset) >> 24) == LAYER_CD;
        DiscIdPtr[1] = 0x01; // DVD layers found
        DiscIdPtr[2] = isCD; // CD layers found
        DiscIdPtr[5] = isCD ? 0xFF : 0x00; // CD signal level
        if (isCD)
            DiscIdPtr[8] = 0xC0;
        DiscIdPtr[10] = 0x00;
        DiscIdPtr[14] = 0x01; // skip low signal check
    }

    DecideDiscType();

    for (int i = 0; i < 16; i++)
        DiscIdPtr[i] = saved[i];
}

void SwitchLayer() {
    cdb[0] = 0x1B; // spoof command to START STOP UNIT

    if (RemountDisc(0)) {
        // requested layer doesn't exist, go back to the default one
        cdb[1] &= ~0x20;
        RemountDisc(0);
    }

    cdb[0] = 0xC0;
    cdb[1] &= ~0x20;
    discChanged = 0; // no UNIT ATTENTION, host asked for the change
    commandStartTime = GetTime(2); // remounting uses up the 9 second read timeout
}

void CmdOmniDriveReadDiscRaw() {
    if (!mediaType)
        ReturnSense(0x02, 0x3A, 0x00); // MEDIUM NOT PRESENT

    readTimeCounter = 0;

    BYTE DiscType = cdb[1] & 0x03;

    // switch to the CD/DVD (SACD) layer of a hybrid disc
    if (mediaType && (cdb[1] & 0x20)) {
        if ((DiscType == 0 && !(DiscIsCD())) || (DiscType == 1 && !(DiscIsDVD())))
            SwitchLayer();
    }

    if (DiscType == 0) {
        if (DiscIsCD())
            ReadCDRaw();
        else
            ReturnSense(0x05, 0x30, 0x02); // CANNOT READ MEDIUM - INCOMPATIBLE FORMAT
    }
        
    else if (DiscType == 1) {
        if (DiscIsDVD())
            ReadDVDRaw();
        else
            ReturnSense(0x05, 0x30, 0x02); // CANNOT READ MEDIUM - INCOMPATIBLE FORMAT
    }

    else if (DiscType == 2) {
        if (DiscIsBD())
            ReadBDRaw();
        else
            ReturnSense(0x05, 0x30, 0x02); // CANNOT READ MEDIUM - INCOMPATIBLE FORMAT
    }
    else {
        ReturnSense(0x05, 0x24, 0x00); // INVALID FIELD IN CDB 
    }
}
