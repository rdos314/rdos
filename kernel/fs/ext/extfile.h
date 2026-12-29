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
# extfile.h
# Ext file class
#
########################################################################*/

#ifndef _EXTFILE_H
#define _EXTFILE_H

#include "file.h"
#include "extvol.h"

class TExtFile : public TFile
{
public:
    TExtFile(TExtVol *Vol, TExtMap *Map, TDir *ParentDir, int ParentIndex, int BytesPerSector, int OffsetSector, long long ZeroSector, int ZeroCount);
    virtual ~TExtFile();

    bool HasHole(long long StartSector, long long EndSector);

    virtual bool GrowDisc(long long Size);

protected:
    virtual void SetRead(long long StartSector, int Sectors);
    virtual long long GetSector(long long RelSector);
    virtual bool SetDiscSize(long long Size);

    virtual void HandleUpdateReq(long long pos, int size);
    virtual TFileReq *HandleGrowReq(long long size);
    virtual void HandleSizeReq(long long size);
    virtual void HandleDeleteReq();

    TExtMap *FMap;
    int FSectorsPerBlock;
    long long FZeroSector;
    int FZeroCount;
    bool FLogged;
};

#endif
