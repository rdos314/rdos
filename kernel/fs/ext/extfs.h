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
# extfs.h
# Ext FS class
#
########################################################################*/

#ifndef _EXTFS_H
#define _EXTFS_H

#include "fs.h"
#include "extvol.h"

// Reads the volume through the partition server

class TExtPart : public TExtVol
{
public:
    TExtPart(TPartServer *Server);
    virtual ~TExtPart();

    virtual bool ReadSectors(long long Sector, int Count, char *Buf);

protected:
    TPartServer *FServer;
};

// Read-only file system server for ext2, ext3 and ext4

class TExtFs : public TFs
{
public:
    TExtFs(TPartServer *Server, TExtPart *Vol);
    virtual ~TExtFs();

    virtual long long GetFreeSectors();
    virtual TDir *CacheRootDir();
    virtual TDir *CacheDir(TDir *ParentDir, int ParentIndex, long long Inode);
    virtual TFile *OpenFile(TDir *ParentDir, int ParentIndex, long long Inode);
    virtual bool CreateDir(TDir *ParentDir, const char *Name);
    virtual bool CreateFile(TDir *ParentDir, const char *Name, int Attrib);

protected:
    void InitZero();

    TExtPart *FVol;

    TPartReq *FZeroReq;
    TPartReqEntry *FZeroEntry;
    long long FZeroSector;
    int FZeroCount;
};

#endif
