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
# extvol.h
# Ext volume format
#
########################################################################*/

#ifndef _EXTVOL_H
#define _EXTVOL_H

#pragma pack( push, 1 )

struct TExtSuper
{
    unsigned int InodesCount;
    unsigned int BlocksCountLo;
    unsigned int ReservedBlocksLo;
    unsigned int FreeBlocksLo;
    unsigned int FreeInodes;
    unsigned int FirstDataBlock;
    unsigned int LogBlockSize;
    unsigned int LogClusterSize;
    unsigned int BlocksPerGroup;
    unsigned int ClustersPerGroup;
    unsigned int InodesPerGroup;
    unsigned int MountTime;
    unsigned int WriteTime;
    unsigned short int MountCount;
    unsigned short int MaxMountCount;
    unsigned short int Magic;
    unsigned short int State;
    unsigned short int Errors;
    unsigned short int MinorRev;
    unsigned int LastCheck;
    unsigned int CheckInterval;
    unsigned int CreatorOs;
    unsigned int RevLevel;
    unsigned short int ReservedUid;
    unsigned short int ReservedGid;
    unsigned int FirstInode;
    unsigned short int InodeSize;
    unsigned short int BlockGroup;
    unsigned int Compat;
    unsigned int Incompat;
    unsigned int RoCompat;
    char Uuid[16];
    char VolumeName[16];
    char LastMounted[64];
    unsigned int AlgoBitmap;
    unsigned char PreallocBlocks;
    unsigned char PreallocDirBlocks;
    unsigned short int ReservedGdtBlocks;
    char JournalUuid[16];
    unsigned int JournalInode;
    unsigned int JournalDev;
    unsigned int LastOrphan;
    unsigned int HashSeed[4];
    unsigned char HashVersion;
    unsigned char JournalBackup;
    unsigned short int DescSize;
    unsigned int MountOptions;
    unsigned int FirstMetaBg;
    unsigned int MkfsTime;
    unsigned int JournalBlocks[17];
    unsigned int BlocksCountHi;
    unsigned int ReservedBlocksHi;
    unsigned int FreeBlocksHi;
    char Resv1[0x24C - 0x15C];
    unsigned int BackupGroups[2];
    char Resv2[1024 - 0x254];
};

struct TExtGroup
{
    unsigned int BlockBitmapLo;
    unsigned int InodeBitmapLo;
    unsigned int InodeTableLo;
    unsigned short int FreeBlocksLo;
    unsigned short int FreeInodesLo;
    unsigned short int UsedDirsLo;
    unsigned short int Flags;
    unsigned int ExcludeBitmapLo;
    unsigned short int BlockBitmapSumLo;
    unsigned short int InodeBitmapSumLo;
    unsigned short int UnusedInodesLo;
    unsigned short int Checksum;

    // only if the descriptor size is 64 bytes or more

    unsigned int BlockBitmapHi;
    unsigned int InodeBitmapHi;
    unsigned int InodeTableHi;
    char Resv[20];
};

struct TExtInode
{
    unsigned short int Mode;
    unsigned short int UidLo;
    unsigned int SizeLo;
    unsigned int AccessTime;
    unsigned int ChangeTime;
    unsigned int ModifyTime;
    unsigned int DeleteTime;
    unsigned short int GidLo;
    unsigned short int Links;
    unsigned int BlocksLo;
    unsigned int Flags;
    unsigned int Osd1;
    unsigned int Block[15];
    unsigned int Generation;
    unsigned int FileAclLo;
    unsigned int SizeHi;
    unsigned int FragAddr;
    unsigned short int BlocksHi;
    unsigned short int FileAclHi;
    unsigned short int UidHi;
    unsigned short int GidHi;
    unsigned short int ChecksumLo;
    unsigned short int Resv;

    // only if the inode size is more than 128 bytes and ExtraSize covers it

    unsigned short int ExtraSize;
    unsigned short int ChecksumHi;
    unsigned int ChangeTimeExtra;
    unsigned int ModifyTimeExtra;
    unsigned int AccessTimeExtra;
    unsigned int CreateTime;
    unsigned int CreateTimeExtra;
};

struct TExtExtentHeader
{
    unsigned short int Magic;
    unsigned short int Entries;
    unsigned short int Max;
    unsigned short int Depth;
    unsigned int Generation;
};

struct TExtExtent
{
    unsigned int Block;
    unsigned short int Len;
    unsigned short int StartHi;
    unsigned int StartLo;
};

struct TExtExtentIndex
{
    unsigned int Block;
    unsigned int LeafLo;
    unsigned short int LeafHi;
    unsigned short int Resv;
};

struct TExtDirEntry
{
    unsigned int Inode;
    unsigned short int RecLen;
    unsigned char NameLen;
    unsigned char FileType;
    char Name[1];
};

#pragma pack( pop )

#define EXT_MAGIC               0xEF53
#define EXT_EXTENT_MAGIC        0xF30A
#define EXT_ROOT_INODE          2

#define EXT_COMPAT_SPARSE2      0x200

#define EXT_INCOMPAT_FILETYPE   0x2
#define EXT_INCOMPAT_RECOVER    0x4
#define EXT_INCOMPAT_META_BG    0x10
#define EXT_INCOMPAT_EXTENTS    0x40
#define EXT_INCOMPAT_64BIT      0x80
#define EXT_INCOMPAT_MMP        0x100
#define EXT_INCOMPAT_FLEX_BG    0x200
#define EXT_INCOMPAT_EA_INODE   0x400
#define EXT_INCOMPAT_CSUM_SEED  0x2000
#define EXT_INCOMPAT_LARGEDIR   0x4000
#define EXT_INCOMPAT_ENCRYPT    0x10000
#define EXT_INCOMPAT_CASEFOLD   0x20000

// Features that don't matter, or are handled, when only reading

#define EXT_INCOMPAT_SUPPORTED  (EXT_INCOMPAT_FILETYPE | EXT_INCOMPAT_RECOVER | \
                                 EXT_INCOMPAT_META_BG | EXT_INCOMPAT_EXTENTS | \
                                 EXT_INCOMPAT_64BIT | EXT_INCOMPAT_MMP | \
                                 EXT_INCOMPAT_FLEX_BG | EXT_INCOMPAT_EA_INODE | \
                                 EXT_INCOMPAT_CSUM_SEED | EXT_INCOMPAT_LARGEDIR | \
                                 EXT_INCOMPAT_ENCRYPT | EXT_INCOMPAT_CASEFOLD)

#define EXT_ROCOMPAT_SPARSE     0x1
#define EXT_ROCOMPAT_GDT_CSUM   0x10
#define EXT_ROCOMPAT_BIGALLOC   0x200
#define EXT_ROCOMPAT_META_CSUM  0x400

#define EXT_GROUP_BLOCK_UNINIT  0x2

#define EXT_FLAG_ENCRYPT        0x800
#define EXT_FLAG_EXTENTS        0x80000
#define EXT_FLAG_EA_INODE       0x200000
#define EXT_FLAG_INLINE_DATA    0x10000000

#define EXT_MODE_TYPE           0xF000
#define EXT_MODE_DIR            0x4000
#define EXT_MODE_FILE           0x8000
#define EXT_MODE_LINK           0xA000

#define EXT_HOLE                0
#define EXT_BAD_BLOCK           -1

#define EXT_MAX_LINKS           8

class TExtVol
{
public:
    TExtVol(int BytesPerSector, long long SectorCount);
    virtual ~TExtVol();

    bool Init();

    // Returns false if the sectors cannot be read

    virtual bool ReadSectors(long long Sector, int Count, char *Buf) = 0;

    bool ReadBlock(long long Block, char *Buf);
    bool IsValidBlock(long long Block);

    bool ReadInode(unsigned int Inode, struct TExtInode *Data);
    bool IsReadable(struct TExtInode *Data);
    long long GetSize(struct TExtInode *Data);

    bool Find(unsigned int DirInode, const char *Name, int Len, unsigned int *Inode);
    bool FollowLink(unsigned int DirInode, unsigned int *Inode, struct TExtInode *Data);

    bool FindFreeArea(int SectorsPerPage, int OffsetSector, int MaxSectors, long long *Sector, int *Count);

    long long GetFreeSectors();

    int BlockSize;
    int SectorsPerBlock;
    long long BlockCount;

protected:
    bool ReadGroup(unsigned int Group, struct TExtGroup *Desc);
    bool HasSuper(unsigned int Group);
    long long GetDescBlock(unsigned int Nr);
    bool FollowPath(unsigned int DirInode, struct TExtInode *Link, unsigned int *Inode, int *Count);

    int FBytesPerSector;
    long long FSectorCount;

    struct TExtSuper FSuper;
    int FInodeSize;
    int FDescSize;
    unsigned int FGroupCount;
    unsigned int FIncompat;

    long long FDescBlock;
    char *FDescBuf;

    long long FInodeBlock;
    char *FInodeBuf;
};

struct TExtRun
{
    unsigned int Block;
    unsigned int Count;
    long long Start;
};

// Converts from block in file to block in partition

class TExtMap
{
public:
    TExtMap(TExtVol *Vol);
    ~TExtMap();

    bool Init(struct TExtInode *Data);

    long long GetBlock(long long Block);

protected:
    bool AddRun(unsigned int Block, unsigned int Count, long long Start);
    bool AddNode(char *Node, int Size, int Depth);

    long long GetRunBlock(long long Block);
    long long GetIndirectBlock(long long Block);

    TExtVol *FVol;
    unsigned int FBlockArr[15];
    bool FExtents;

    struct TExtRun *FRunArr;
    int FRunCount;
    int FMaxRunCount;
    int FLastRun;
    long long FNextBlock;

    long long FIndBlock[3];
    char *FIndBuf[3];
};

// Goes through a directory

class TExtScan
{
public:
    TExtScan(TExtVol *Vol);
    ~TExtScan();

    bool Init(struct TExtInode *Data);

    // Name must have room for 256 characters

    bool GetNext(unsigned int *Inode, char *Name);
    bool IsBad();

protected:
    TExtVol *FVol;
    TExtMap FMap;
    char *FBuf;
    bool FValid;
    bool FBad;
    int FPos;
    long long FBlock;
    long long FBlockCount;
};

#endif
