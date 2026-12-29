/*#######################################################################
# RDOS operating system
# Copyright (C) 1988-2025, Leif Ekblad
#
# MIT License
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.
#
# The author of this program may be contacted at leif@rdos.net
#
# extfs.cpp
# Ext FS class
#
########################################################################*/

#include <stdio.h>
#include <string.h>
#include <rdos.h>
#include <serv.h>
#include "extfs.h"
#include "extdir.h"
#include "extfile.h"

#define ZERO_SIZE   0x10000

/*##########################################################################
#
#   Name       : TExtPart::TExtPart
#
#   Purpose....: Partition volume constructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtPart::TExtPart(TPartServer *Server)
  : TExtVol(Server->GetBytesPerSector(), Server->GetPartSectors())
{
    FServer = Server;
}

/*##########################################################################
#
#   Name       : TExtPart::~TExtPart
#
#   Purpose....: Partition volume destructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtPart::~TExtPart()
{
}

/*##########################################################################
#
#   Name       : TExtPart::ReadSectors
#
#   Purpose....: Read sectors
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtPart::ReadSectors(long long Sector, int Count, char *Buf)
{
    char *Data;

    if (Sector < 0 || Count <= 0 || Sector + Count > FSectorCount)
        return false;

    TPartReq req(FServer);
    TPartReqEntry e1(&req, Sector, Count);

    req.WaitForever();

    Data = e1.Map();

    if (!Data || !FServer->IsActive())
        return false;

    memcpy(Buf, Data, Count * FBytesPerSector);
    return true;
}

/*##########################################################################
#
#   Name       : TExtFs::TExtFs
#
#   Purpose....: Ext FS constructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtFs::TExtFs(TPartServer *Server, TExtPart *Vol)
  : TFs(Server)
{
    FVol = Vol;

    FZeroReq = 0;
    FZeroEntry = 0;
    FZeroSector = 0;
    FZeroCount = 0;

    InitZero();
}

/*##########################################################################
#
#   Name       : TExtFs::~TExtFs
#
#   Purpose....: Ext FS destructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtFs::~TExtFs()
{
    if (FZeroEntry)
        delete FZeroEntry;

    if (FZeroReq)
        delete FZeroReq;

    delete FVol;
}

/*##########################################################################
#
#   Name       : TExtFs::InitZero
#
#   Purpose....: Setup zeros for holes in files
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
void TExtFs::InitZero()
{
    char *Data;

    // Files are mapped directly to the disc cache, so every part of a file must have a sector.
    // Holes use the cache of a free area. It's cleared here, but it's never written to the disc.

    if (!FVol->FindFreeArea(FSectorsPerPage, FOffsetSector, ZERO_SIZE / FBytesPerSector, &FZeroSector, &FZeroCount))
    {
        printf("No free area, files with holes cannot be opened\r\n");
        return;
    }

    FZeroReq = new TPartReq(FServer);
    FZeroEntry = new TPartReqEntry(FZeroReq, FZeroSector, FZeroCount, true);
    FZeroReq->WaitForever();

    // The area might already have been in the cache

    Data = FZeroEntry->Map();
    if (Data)
    {
        memset(Data, 0, FZeroCount * FBytesPerSector);
        FZeroEntry->Unmap();
    }
    else
        FZeroCount = 0;
}

/*##########################################################################
#
#   Name       : TExtFs::GetFreeSectors
#
#   Purpose....: Get free sectors
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
long long TExtFs::GetFreeSectors()
{
    return FVol->GetFreeSectors();
}

/*##########################################################################
#
#   Name       : TExtFs::CacheRootDir
#
#   Purpose....: Cache root dir
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TDir *TExtFs::CacheRootDir()
{
    return new TExtDir(FVol, 0, 0, EXT_ROOT_INODE);
}

/*##########################################################################
#
#   Name       : TExtFs::CacheDir
#
#   Purpose....: Cache dir
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TDir *TExtFs::CacheDir(TDir *ParentDir, int ParentIndex, long long Inode)
{
    return new TExtDir(FVol, ParentDir, ParentIndex, (unsigned int)Inode);
}

/*##########################################################################
#
#   Name       : TExtFs::OpenFile
#
#   Purpose....: Open file. Returns 0 if the file cannot be read
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TFile *TExtFs::OpenFile(TDir *ParentDir, int ParentIndex, long long Inode)
{
    struct TExtInode Data;
    TExtMap *Map;
    TExtFile *File;

    if (!FVol->ReadInode((unsigned int)Inode, &Data))
        return 0;

    if ((Data.Mode & EXT_MODE_TYPE) != EXT_MODE_FILE || !FVol->IsReadable(&Data))
        return 0;

    Map = new TExtMap(FVol);

    if (!Map->Init(&Data))
    {
        printf("Invalid block list in inode %d\r\n", (int)Inode);
        delete Map;
        return 0;
    }

    File = new TExtFile(FVol, Map, ParentDir, ParentIndex, FBytesPerSector, FOffsetSector, FZeroSector, FZeroCount);

    if (!FZeroCount)
    {
        if (File->HasHole(0, (FVol->GetSize(&Data) + FBytesPerSector - 1) / FBytesPerSector))
        {
            printf("Cannot open file with holes, inode %d\r\n", (int)Inode);
            delete File;
            return 0;
        }
    }

    return File;
}

/*##########################################################################
#
#   Name       : TExtFs::CreateDir
#
#   Purpose....: Create dir, not supported
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtFs::CreateDir(TDir *ParentDir, const char *Name)
{
    return false;
}

/*##########################################################################
#
#   Name       : TExtFs::CreateFile
#
#   Purpose....: Create file, not supported
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtFs::CreateFile(TDir *ParentDir, const char *Name, int Attrib)
{
    return false;
}
