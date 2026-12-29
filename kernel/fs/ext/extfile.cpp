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
# extfile.cpp
# Ext file class
#
########################################################################*/

#include <stdio.h>
#include <string.h>
#include <rdos.h>
#include <serv.h>
#include "extfile.h"

// Read at least this much, and at most 1 MB

#define READ_SIZE       0x10000
#define MAX_READ_SIZE   0x100000

/*##########################################################################
#
#   Name       : TExtFile::TExtFile
#
#   Purpose....: Ext file constructor. Takes over the map
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtFile::TExtFile(TExtVol *Vol, TExtMap *Map, TDir *ParentDir, int ParentIndex, int BytesPerSector, int OffsetSector, long long ZeroSector, int ZeroCount)
  : TFile(ParentDir, ParentIndex, BytesPerSector, OffsetSector)
{
    FMap = Map;
    FSectorsPerBlock = Vol->SectorsPerBlock;
    FZeroSector = ZeroSector;
    FZeroCount = ZeroCount;
    FLogged = false;
}

/*##########################################################################
#
#   Name       : TExtFile::~TExtFile
#
#   Purpose....: Ext file destructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtFile::~TExtFile()
{
    delete FMap;
}

/*##########################################################################
#
#   Name       : TExtFile::HasHole
#
#   Purpose....: Check if there are holes between the sectors
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtFile::HasHole(long long StartSector, long long EndSector)
{
    long long Block;
    long long EndBlock;

    if (StartSector >= EndSector)
        return false;

    Block = StartSector / FSectorsPerBlock;
    EndBlock = (EndSector - 1) / FSectorsPerBlock;

    while (Block <= EndBlock)
    {
        if (FMap->GetBlock(Block) <= 0)
            return true;
        Block++;
    }

    return false;
}

/*##########################################################################
#
#   Name       : TExtFile::GetSector
#
#   Purpose....: Get sector in partition
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
long long TExtFile::GetSector(long long RelSector)
{
    long long Block;

    if (RelSector < 0 || RelSector >= Info->SectorCount)
        return 0;

    Block = FMap->GetBlock(RelSector / FSectorsPerBlock);

    if (Block > 0)
        return Block * FSectorsPerBlock + RelSector % FSectorsPerBlock;

    if (Block == EXT_BAD_BLOCK && !FLogged)
    {
        FLogged = true;
        printf("Invalid block list in %s\r\n", Info->Name);
    }

    if (FZeroCount)
        return FZeroSector + RelSector % FZeroCount;
    else
        return 0;
}

/*##########################################################################
#
#   Name       : TExtFile::SetRead
#
#   Purpose....: Set read params
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
void TExtFile::SetRead(long long StartSector, int Sectors)
{
    long long Pos = StartSector;
    long long Start;
    long long End;
    long long ReqStart;
    long long ReqEnd;
    int Min = READ_SIZE / FBytesPerSector;
    int Max = MAX_READ_SIZE / FBytesPerSector;
    int i;

    FCurrStart = 0;
    FCurrSectors = 0;

    if (Info->SectorCount <= 0)
        return;

    if (Pos < 0)
        Pos = 0;

    if (Pos >= Info->SectorCount)
        Pos = Info->SectorCount - 1;

    if (Sectors < 1)
        Sectors = 1;

    if (Sectors > Max)
        Sectors = Max;

    Start = Pos - Pos % Min;
    End = Pos + Sectors + Min - 1;
    End -= End % Min;

    if (End > Start + Max)
        End = Start + Max;

    if (End > Info->SectorCount)
        End = Info->SectorCount;

    if (HasHole(Start, End))
    {
        // Don't use the same zeros more than once in a request

        if (!FZeroCount)
            return;

        ReqStart = Pos - Pos % FZeroCount;
        ReqEnd = ReqStart + FZeroCount;

        if (Start < ReqStart)
            Start = ReqStart;

        if (End > ReqEnd)
            End = ReqEnd;
    }
    else
    {
        // Avoid splitting pages if the blocks aren't aligned to pages

        for (i = 0; i < FSectorsPerPage; i++)
        {
            if (Start == 0 || (GetSector(Start) + FOffsetSector) % FSectorsPerPage == 0)
                break;

            if (GetSector(Start - 1) + 1 != GetSector(Start))
                break;

            Start--;
        }

        for (i = 0; i < FSectorsPerPage; i++)
        {
            if (End >= Info->SectorCount || (GetSector(End - 1) + 1 + FOffsetSector) % FSectorsPerPage == 0)
                break;

            if (GetSector(End - 1) + 1 != GetSector(End))
                break;

            End++;
        }
    }

    // Remove parts that already have requests

    for (i = 0; i < FCurrActiveCount && Start < End; i++)
    {
        if (FActiveArr[i]->IsEnabled())
        {
            ReqStart = FActiveArr[i]->SectPos;
            ReqEnd = ReqStart + FActiveArr[i]->SectorCount;

            if (ReqEnd > Start && ReqStart < End)
            {
                if (ReqStart > Pos)
                    End = ReqStart;
                else
                {
                    Start = ReqEnd;

                    // The position is already requested, so read ahead

                    if (Start > Pos)
                    {
                        Pos = Start;
                        FCurrPos = Pos;
                    }
                }
            }
        }
    }

    if (Start < End)
    {
        FCurrStart = Start;
        FCurrSectors = (int)(End - Start);
    }
}

/*##########################################################################
#
#   Name       : TExtFile::GrowDisc
#
#   Purpose....: Grow disc size, not supported
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtFile::GrowDisc(long long Size)
{
    return false;
}

/*##########################################################################
#
#   Name       : TExtFile::SetDiscSize
#
#   Purpose....: Set disc size, not supported
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtFile::SetDiscSize(long long Size)
{
    return false;
}

/*##########################################################################
#
#   Name       : TExtFile::HandleUpdateReq
#
#   Purpose....: Handle update. Never write to the disc
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
void TExtFile::HandleUpdateReq(long long pos, int size)
{
}

/*##########################################################################
#
#   Name       : TExtFile::HandleGrowReq
#
#   Purpose....: Handle grow. Just let the writer continue
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TFileReq *TExtFile::HandleGrowReq(long long size)
{
    ServNotifyVfsFileReq(Handle, Info->DiscSize, 0x7FFFFFFF);
    return 0;
}

/*##########################################################################
#
#   Name       : TExtFile::HandleSizeReq
#
#   Purpose....: Handle size req, not supported
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
void TExtFile::HandleSizeReq(long long size)
{
}

/*##########################################################################
#
#   Name       : TExtFile::HandleDeleteReq
#
#   Purpose....: Handle delete req, not supported
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
void TExtFile::HandleDeleteReq()
{
}
