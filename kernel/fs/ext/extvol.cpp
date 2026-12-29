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
# extvol.cpp
# Ext volume format. Only depends on ReadSectors
#
########################################################################*/

#include <stdio.h>
#include <string.h>
#include "extvol.h"

/*##########################################################################
#
#   Name       : TExtVol::TExtVol
#
#   Purpose....: Volume constructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtVol::TExtVol(int BytesPerSector, long long SectorCount)
{
    FBytesPerSector = BytesPerSector;
    FSectorCount = SectorCount;

    BlockSize = 0;
    SectorsPerBlock = 0;
    BlockCount = 0;

    FInodeSize = 0;
    FDescSize = 0;
    FGroupCount = 0;
    FIncompat = 0;

    FDescBlock = -1;
    FDescBuf = 0;

    FInodeBlock = -1;
    FInodeBuf = 0;
}

/*##########################################################################
#
#   Name       : TExtVol::~TExtVol
#
#   Purpose....: Volume destructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtVol::~TExtVol()
{
    if (FDescBuf)
        delete[] FDescBuf;

    if (FInodeBuf)
        delete[] FInodeBuf;
}

/*##########################################################################
#
#   Name       : TExtVol::Init
#
#   Purpose....: Read and check super block
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::Init()
{
    char *Buf;
    bool ok;
    int Sectors;
    int Size;
    int Ratio;
    long long Groups;
    unsigned int Unknown;

    // The super block is always 1024 bytes from the start

    Sectors = 2048 / FBytesPerSector;
    if (Sectors == 0)
        Sectors = 1;

    if (FSectorCount < Sectors)
        return false;

    Buf = new char[Sectors * FBytesPerSector];
    ok = ReadSectors(0, Sectors, Buf);
    if (ok)
        memcpy(&FSuper, Buf + 1024, sizeof(struct TExtSuper));
    delete[] Buf;

    if (!ok)
    {
        printf("Cannot read super block\r\n");
        return false;
    }

    if (FSuper.Magic != EXT_MAGIC)
    {
        printf("Not an ext file system\r\n");
        return false;
    }

    if (FSuper.RevLevel == 0)
    {
        FSuper.InodeSize = 128;
        FSuper.Compat = 0;
        FSuper.Incompat = 0;
        FSuper.RoCompat = 0;
    }

    FIncompat = FSuper.Incompat;

    Unknown = FIncompat & ~EXT_INCOMPAT_SUPPORTED;
    if (Unknown)
    {
        printf("Unsupported ext features: %08lX\r\n", Unknown);
        return false;
    }

    if (FIncompat & EXT_INCOMPAT_RECOVER)
        printf("The ext journal isn't empty, the latest changes might be missing\r\n");

    if (FSuper.LogBlockSize > 2)
    {
        printf("Unsupported ext block size\r\n");
        return false;
    }

    BlockSize = 1024 << FSuper.LogBlockSize;

    if (BlockSize < FBytesPerSector)
    {
        printf("The ext block size is less than the sector size\r\n");
        return false;
    }

    SectorsPerBlock = BlockSize / FBytesPerSector;

    BlockCount = FSuper.BlocksCountLo;
    if (FIncompat & EXT_INCOMPAT_64BIT)
        BlockCount += (long long)FSuper.BlocksCountHi << 32;

    if (BlockCount <= 0 || BlockCount > FSectorCount / SectorsPerBlock || FSuper.FirstDataBlock > 1 || BlockCount <= FSuper.FirstDataBlock)
    {
        printf("Partition size mismatch: Part: %lld sectors, ext: %lld blocks\r\n", FSectorCount, BlockCount);
        return false;
    }

    Ratio = 1;
    if (FSuper.RoCompat & EXT_ROCOMPAT_BIGALLOC)
    {
        if (FSuper.LogClusterSize < FSuper.LogBlockSize || FSuper.LogClusterSize > 20)
        {
            printf("Invalid ext cluster size\r\n");
            return false;
        }
        Ratio = 1 << (FSuper.LogClusterSize - FSuper.LogBlockSize);
    }

    if (FSuper.BlocksPerGroup == 0 || FSuper.BlocksPerGroup / Ratio > 8 * BlockSize ||
        FSuper.InodesPerGroup == 0 || FSuper.InodesPerGroup > 8 * BlockSize)
    {
        printf("Invalid ext group size\r\n");
        return false;
    }

    Size = FSuper.InodeSize;
    if (Size < 128 || Size > BlockSize || (Size & (Size - 1)))
    {
        printf("Invalid ext inode size: %d\r\n", Size);
        return false;
    }
    FInodeSize = Size;

    FDescSize = 32;
    if (FIncompat & EXT_INCOMPAT_64BIT)
    {
        Size = FSuper.DescSize;
        if (Size < 64 || Size > 1024 || (Size & (Size - 1)))
        {
            printf("Invalid ext group descriptor size: %d\r\n", Size);
            return false;
        }
        FDescSize = Size;
    }

    Groups = (BlockCount - FSuper.FirstDataBlock + FSuper.BlocksPerGroup - 1) / FSuper.BlocksPerGroup;

    if (Groups > 0x7FFFFFFF || Groups * FSuper.InodesPerGroup < FSuper.InodesCount || FSuper.InodesCount < EXT_ROOT_INODE)
    {
        printf("Invalid ext inode count\r\n");
        return false;
    }

    FGroupCount = (unsigned int)Groups;

    FDescBuf = new char[BlockSize];
    FInodeBuf = new char[BlockSize];

    return true;
}

/*##########################################################################
#
#   Name       : TExtVol::IsValidBlock
#
#   Purpose....: Check if block can be used for data
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::IsValidBlock(long long Block)
{
    return Block > 0 && Block < BlockCount;
}

/*##########################################################################
#
#   Name       : TExtVol::ReadBlock
#
#   Purpose....: Read block
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::ReadBlock(long long Block, char *Buf)
{
    if (IsValidBlock(Block))
        return ReadSectors(Block * SectorsPerBlock, SectorsPerBlock, Buf);
    else
        return false;
}

/*##########################################################################
#
#   Name       : TExtVol::HasSuper
#
#   Purpose....: Check if group has a copy of the super block
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::HasSuper(unsigned int Group)
{
    unsigned int Base;
    unsigned int Val;

    if (Group == 0)
        return true;

    if (FSuper.Compat & EXT_COMPAT_SPARSE2)
        return Group == FSuper.BackupGroups[0] || Group == FSuper.BackupGroups[1];

    if (Group == 1 || !(FSuper.RoCompat & EXT_ROCOMPAT_SPARSE))
        return true;

    // Powers of 3, 5 and 7

    for (Base = 3; Base <= 7; Base += 2)
    {
        Val = Group;
        while (Val % Base == 0)
            Val = Val / Base;

        if (Val == 1)
            return true;
    }

    return false;
}

/*##########################################################################
#
#   Name       : TExtVol::GetDescBlock
#
#   Purpose....: Get position of group descriptor block
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
long long TExtVol::GetDescBlock(unsigned int Nr)
{
    long long Block;
    unsigned int Group;

    if (!(FIncompat & EXT_INCOMPAT_META_BG) || Nr < FSuper.FirstMetaBg)
        return 1024 / BlockSize + 1 + (long long)Nr;

    Group = Nr * (BlockSize / FDescSize);
    Block = (long long)Group * FSuper.BlocksPerGroup + FSuper.FirstDataBlock;

    if (HasSuper(Group))
        Block++;

    // The super block is in block 1 even if the first group starts at block 0

    if (BlockSize == 1024 && Nr == 0 && FSuper.FirstDataBlock == 0)
        Block++;

    return Block;
}

/*##########################################################################
#
#   Name       : TExtVol::ReadGroup
#
#   Purpose....: Read group descriptor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::ReadGroup(unsigned int Group, struct TExtGroup *Desc)
{
    unsigned int PerBlock = BlockSize / FDescSize;
    long long Block;
    int Size;

    if (Group >= FGroupCount)
        return false;

    Block = GetDescBlock(Group / PerBlock);

    if (Block != FDescBlock)
    {
        FDescBlock = -1;
        if (!ReadBlock(Block, FDescBuf))
            return false;
        FDescBlock = Block;
    }

    Size = sizeof(struct TExtGroup);
    if (FDescSize < Size)
        Size = FDescSize;

    memset(Desc, 0, sizeof(struct TExtGroup));
    memcpy(Desc, FDescBuf + (Group % PerBlock) * FDescSize, Size);
    return true;
}

/*##########################################################################
#
#   Name       : TExtVol::ReadInode
#
#   Purpose....: Read inode
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::ReadInode(unsigned int Inode, struct TExtInode *Data)
{
    struct TExtGroup Desc;
    unsigned int Index;
    unsigned int PerBlock;
    long long Block;
    int Size;

    if (Inode == 0 || Inode > FSuper.InodesCount)
        return false;

    if (!ReadGroup((Inode - 1) / FSuper.InodesPerGroup, &Desc))
        return false;

    Index = (Inode - 1) % FSuper.InodesPerGroup;
    PerBlock = BlockSize / FInodeSize;

    Block = Desc.InodeTableLo + ((long long)Desc.InodeTableHi << 32);
    if (!IsValidBlock(Block))
        return false;

    Block += Index / PerBlock;

    if (Block != FInodeBlock)
    {
        FInodeBlock = -1;
        if (!ReadBlock(Block, FInodeBuf))
            return false;
        FInodeBlock = Block;
    }

    Size = sizeof(struct TExtInode);
    if (FInodeSize < Size)
        Size = FInodeSize;

    memset(Data, 0, sizeof(struct TExtInode));
    memcpy(Data, FInodeBuf + (Index % PerBlock) * FInodeSize, Size);

    // Ignore the extra fields that aren't used

    Size = 128 + Data->ExtraSize;
    if (Size < 132)
        Size = 128;

    if (Size < sizeof(struct TExtInode))
        memset((char *)Data + Size, 0, sizeof(struct TExtInode) - Size);

    return true;
}

/*##########################################################################
#
#   Name       : TExtVol::IsReadable
#
#   Purpose....: Check if the contents can be read
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::IsReadable(struct TExtInode *Data)
{
    if (Data->Flags & (EXT_FLAG_ENCRYPT | EXT_FLAG_EA_INODE | EXT_FLAG_INLINE_DATA))
        return false;

    if (GetSize(Data) < 0)
        return false;

    return true;
}

/*##########################################################################
#
#   Name       : TExtVol::GetSize
#
#   Purpose....: Get size in bytes
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
long long TExtVol::GetSize(struct TExtInode *Data)
{
    long long Size = Data->SizeLo;
    int Type = Data->Mode & EXT_MODE_TYPE;

    if (Type == EXT_MODE_FILE || (Type == EXT_MODE_DIR && (FIncompat & EXT_INCOMPAT_LARGEDIR)))
        Size += (long long)Data->SizeHi << 32;

    return Size;
}

/*##########################################################################
#
#   Name       : TExtVol::GetFreeSectors
#
#   Purpose....: Get free sectors
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
long long TExtVol::GetFreeSectors()
{
    long long Blocks = FSuper.FreeBlocksLo;

    if (FIncompat & EXT_INCOMPAT_64BIT)
        Blocks += (long long)FSuper.FreeBlocksHi << 32;

    if (Blocks < 0 || Blocks > BlockCount)
        Blocks = 0;

    return Blocks * SectorsPerBlock;
}

/*##########################################################################
#
#   Name       : TExtVol::Find
#
#   Purpose....: Find name in directory
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::Find(unsigned int DirInode, const char *Name, int Len, unsigned int *Inode)
{
    struct TExtInode Data;
    TExtScan Scan(this);
    char *Entry;
    unsigned int Curr;
    bool found = false;

    if (!ReadInode(DirInode, &Data))
        return false;

    if ((Data.Mode & EXT_MODE_TYPE) != EXT_MODE_DIR || !IsReadable(&Data))
        return false;

    if (!Scan.Init(&Data))
        return false;

    Entry = new char[256];

    while (!found && Scan.GetNext(&Curr, Entry))
    {
        if ((int)strlen(Entry) == Len && !memcmp(Entry, Name, Len))
        {
            *Inode = Curr;
            found = true;
        }
    }

    delete[] Entry;
    return found;
}

/*##########################################################################
#
#   Name       : TExtVol::FollowPath
#
#   Purpose....: Follow the path in a symbolic link
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::FollowPath(unsigned int DirInode, struct TExtInode *Link, unsigned int *Inode, int *Count)
{
    struct TExtInode Data;
    long long Size = GetSize(Link);
    unsigned int Curr;
    unsigned int Next;
    char *Path;
    char *Ptr;
    int Len;
    bool ok = true;

    (*Count)++;
    if (*Count > EXT_MAX_LINKS)
        return false;

    if (!IsReadable(Link) || Size <= 0 || Size >= BlockSize)
        return false;

    Path = new char[BlockSize];

    // Short links are in the inode

    if (Size < sizeof(Link->Block) && !(Link->Flags & EXT_FLAG_EXTENTS))
        memcpy(Path, Link->Block, (int)Size);
    else
    {
        TExtMap Map(this);

        ok = Map.Init(Link);
        if (ok)
            ok = ReadBlock(Map.GetBlock(0), Path);
    }

    if (ok)
    {
        Path[(int)Size] = 0;
        Ptr = Path;
        Curr = DirInode;

        if (*Ptr == '/')
            Curr = EXT_ROOT_INODE;

        while (ok)
        {
            while (*Ptr == '/')
                Ptr++;

            Len = 0;
            while (Ptr[Len] && Ptr[Len] != '/')
                Len++;

            if (Len == 0)
                break;

            ok = Find(Curr, Ptr, Len, &Next);
            if (ok)
                ok = ReadInode(Next, &Data);

            if (ok && (Data.Mode & EXT_MODE_TYPE) == EXT_MODE_LINK)
                ok = FollowPath(Curr, &Data, &Next, Count);

            Curr = Next;
            Ptr += Len;
        }
    }

    delete[] Path;

    if (ok)
        *Inode = Curr;

    return ok;
}

/*##########################################################################
#
#   Name       : TExtVol::FollowLink
#
#   Purpose....: Follow symbolic link in directory
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::FollowLink(unsigned int DirInode, unsigned int *Inode, struct TExtInode *Data)
{
    int Count = 0;
    unsigned int Target;

    if (!FollowPath(DirInode, Data, &Target, &Count))
        return false;

    *Inode = Target;
    return ReadInode(Target, Data);
}

/*##########################################################################
#
#   Name       : TExtVol::FindFreeArea
#
#   Purpose....: Find free, page aligned, sectors
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtVol::FindFreeArea(int SectorsPerPage, int OffsetSector, int MaxSectors, long long *Sector, int *Count)
{
    struct TExtGroup Desc;
    unsigned int Group;
    unsigned int Bit;
    unsigned int Bits;
    int SectorsPerBit = SectorsPerBlock;
    long long Base;
    long long Block;
    long long Start;
    long long End;
    long long Diff;
    bool InRun;
    bool Free;
    bool Uninit;
    char *Buf;

    *Sector = 0;
    *Count = 0;

    if (FSuper.RoCompat & EXT_ROCOMPAT_BIGALLOC)
        SectorsPerBit = SectorsPerBlock << (FSuper.LogClusterSize - FSuper.LogBlockSize);

    Uninit = (FSuper.RoCompat & (EXT_ROCOMPAT_GDT_CSUM | EXT_ROCOMPAT_META_CSUM)) != 0;

    Bits = FSuper.BlocksPerGroup / (SectorsPerBit / SectorsPerBlock);

    Buf = new char[BlockSize];

    for (Group = 0; Group < FGroupCount && Group < 256 && *Count < MaxSectors; Group++)
    {
        if (!ReadGroup(Group, &Desc))
            break;

        if (Uninit && (Desc.Flags & EXT_GROUP_BLOCK_UNINIT))
            continue;

        Block = Desc.BlockBitmapLo + ((long long)Desc.BlockBitmapHi << 32);
        if (!ReadBlock(Block, Buf))
            continue;

        Base = ((long long)Group * FSuper.BlocksPerGroup + FSuper.FirstDataBlock) * SectorsPerBlock;
        InRun = false;
        Start = 0;

        for (Bit = 0; Bit <= Bits && *Count < MaxSectors; Bit++)
        {
            End = Base + (long long)Bit * SectorsPerBit;

            Free = false;
            if (Bit < Bits && End + SectorsPerBit <= BlockCount * SectorsPerBlock)
                if (!(Buf[Bit / 8] & (1 << (Bit % 8))))
                    Free = true;

            if (Free)
            {
                if (!InRun)
                {
                    Diff = (End + OffsetSector) % SectorsPerPage;
                    Start = End;
                    if (Diff)
                        Start += SectorsPerPage - Diff;
                    InRun = true;
                }

                End += SectorsPerBit;
            }

            if (InRun)
            {
                Diff = (End - Start) / SectorsPerPage * SectorsPerPage;
                if (Diff > MaxSectors)
                    Diff = MaxSectors;

                if (Diff > *Count)
                {
                    *Sector = Start;
                    *Count = (int)Diff;
                }

                if (!Free)
                    InRun = false;
            }
        }
    }

    delete[] Buf;

    return *Count > 0;
}

/*##########################################################################
#
#   Name       : TExtMap::TExtMap
#
#   Purpose....: Block map constructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtMap::TExtMap(TExtVol *Vol)
{
    int i;

    FVol = Vol;
    FExtents = false;

    FRunArr = 0;
    FRunCount = 0;
    FMaxRunCount = 0;
    FLastRun = 0;
    FNextBlock = 0;

    for (i = 0; i < 3; i++)
    {
        FIndBlock[i] = -1;
        FIndBuf[i] = 0;
    }
}

/*##########################################################################
#
#   Name       : TExtMap::~TExtMap
#
#   Purpose....: Block map destructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtMap::~TExtMap()
{
    int i;

    if (FRunArr)
        delete[] FRunArr;

    for (i = 0; i < 3; i++)
        if (FIndBuf[i])
            delete[] FIndBuf[i];
}

/*##########################################################################
#
#   Name       : TExtMap::AddRun
#
#   Purpose....: Add blocks. They must be in order
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtMap::AddRun(unsigned int Block, unsigned int Count, long long Start)
{
    struct TExtRun *NewArr;
    struct TExtRun *Prev;
    int i;

    if (FRunCount)
    {
        Prev = &FRunArr[FRunCount - 1];

        if ((long long)Prev->Block + Prev->Count == Block && Prev->Start + Prev->Count == Start)
        {
            Prev->Count += Count;
            return true;
        }
    }

    if (FRunCount == FMaxRunCount)
    {
        FMaxRunCount = 2 * FMaxRunCount + 4;
        NewArr = new TExtRun[FMaxRunCount];
        if (!NewArr)
            return false;

        for (i = 0; i < FRunCount; i++)
            NewArr[i] = FRunArr[i];

        if (FRunArr)
            delete[] FRunArr;
        FRunArr = NewArr;
    }

    FRunArr[FRunCount].Block = Block;
    FRunArr[FRunCount].Count = Count;
    FRunArr[FRunCount].Start = Start;
    FRunCount++;

    return true;
}

/*##########################################################################
#
#   Name       : TExtMap::AddNode
#
#   Purpose....: Add node in extent tree
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtMap::AddNode(char *Node, int Size, int Depth)
{
    struct TExtExtentHeader *Header = (struct TExtExtentHeader *)Node;
    struct TExtExtent *Extent = (struct TExtExtent *)(Node + sizeof(struct TExtExtentHeader));
    struct TExtExtentIndex *Index = (struct TExtExtentIndex *)Extent;
    long long Start;
    unsigned int Count;
    bool Unwritten;
    char *Buf;
    bool ok = true;
    int i;

    if (Header->Magic != EXT_EXTENT_MAGIC || Header->Depth != Depth)
        return false;

    if (Header->Entries > (Size - sizeof(struct TExtExtentHeader)) / sizeof(struct TExtExtent))
        return false;

    if (Depth)
    {
        // An empty node isn't valid, and since blocks must be in order, there can be no loops

        if (Header->Entries == 0)
            return false;

        Buf = new char[FVol->BlockSize];

        for (i = 0; i < Header->Entries && ok; i++)
        {
            Start = Index[i].LeafLo + ((long long)Index[i].LeafHi << 32);

            ok = FVol->ReadBlock(Start, Buf);

            if (ok)
                ok = ((struct TExtExtentHeader *)Buf)->Entries != 0;

            if (ok)
                ok = AddNode(Buf, FVol->BlockSize, Depth - 1);
        }

        delete[] Buf;
    }
    else
    {
        for (i = 0; i < Header->Entries && ok; i++)
        {
            Start = Extent[i].StartLo + ((long long)Extent[i].StartHi << 32);
            Count = Extent[i].Len;
            Unwritten = false;

            // Allocated, but not written, blocks contain zeros

            if (Count > 0x8000)
            {
                Count -= 0x8000;
                Unwritten = true;
            }

            if (Count == 0 || Extent[i].Block < FNextBlock)
                ok = false;
            else
            {
                FNextBlock = (long long)Extent[i].Block + Count;

                if (!FVol->IsValidBlock(Start) || !FVol->IsValidBlock(Start + Count - 1))
                    ok = false;
                else
                    if (!Unwritten)
                        ok = AddRun(Extent[i].Block, Count, Start);
            }
        }
    }

    return ok;
}

/*##########################################################################
#
#   Name       : TExtMap::Init
#
#   Purpose....: Setup from inode
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtMap::Init(struct TExtInode *Data)
{
    struct TExtExtentHeader *Header;

    memcpy(FBlockArr, Data->Block, sizeof(FBlockArr));

    if (Data->Flags & EXT_FLAG_EXTENTS)
    {
        FExtents = true;
        Header = (struct TExtExtentHeader *)FBlockArr;

        if (Header->Depth > 5)
            return false;

        return AddNode((char *)FBlockArr, sizeof(FBlockArr), Header->Depth);
    }

    return true;
}

/*##########################################################################
#
#   Name       : TExtMap::GetRunBlock
#
#   Purpose....: Get block with extents
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
long long TExtMap::GetRunBlock(long long Block)
{
    int Low;
    int High;
    int Mid;
    struct TExtRun *Run;

    if (FLastRun < FRunCount)
    {
        Run = &FRunArr[FLastRun];
        if (Block >= Run->Block && Block < (long long)Run->Block + Run->Count)
            return Run->Start + (Block - Run->Block);
    }

    Low = 0;
    High = FRunCount - 1;

    while (Low <= High)
    {
        Mid = (Low + High) / 2;
        Run = &FRunArr[Mid];

        if (Block < Run->Block)
            High = Mid - 1;
        else if (Block >= (long long)Run->Block + Run->Count)
            Low = Mid + 1;
        else
        {
            FLastRun = Mid;
            return Run->Start + (Block - Run->Block);
        }
    }

    return EXT_HOLE;
}

/*##########################################################################
#
#   Name       : TExtMap::GetIndirectBlock
#
#   Purpose....: Get block with block lists
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
long long TExtMap::GetIndirectBlock(long long Block)
{
    long long PerBlock = FVol->BlockSize / 4;
    long long Span;
    long long Curr;
    int Level;
    int Index;

    if (Block < 12)
        Curr = FBlockArr[(int)Block];
    else
    {
        Block -= 12;
        Span = PerBlock;

        for (Level = 0; Level < 3; Level++)
        {
            if (Block < Span)
                break;
            Block -= Span;
            Span = Span * PerBlock;
        }

        if (Level == 3)
            return EXT_BAD_BLOCK;

        Curr = FBlockArr[12 + Level];

        while (Level >= 0 && Curr)
        {
            if (!FIndBuf[Level])
                FIndBuf[Level] = new char[FVol->BlockSize];

            if (FIndBlock[Level] != Curr)
            {
                FIndBlock[Level] = -1;
                if (!FVol->ReadBlock(Curr, FIndBuf[Level]))
                    return EXT_BAD_BLOCK;
                FIndBlock[Level] = Curr;
            }

            Span = Span / PerBlock;
            Index = (int)(Block / Span);
            Block = Block % Span;

            Curr = ((unsigned int *)FIndBuf[Level])[Index];
            Level--;
        }
    }

    if (Curr == 0)
        return EXT_HOLE;

    if (FVol->IsValidBlock(Curr))
        return Curr;
    else
        return EXT_BAD_BLOCK;
}

/*##########################################################################
#
#   Name       : TExtMap::GetBlock
#
#   Purpose....: Get block, EXT_HOLE or EXT_BAD_BLOCK
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
long long TExtMap::GetBlock(long long Block)
{
    if (Block < 0)
        return EXT_BAD_BLOCK;

    if (FExtents)
        return GetRunBlock(Block);
    else
        return GetIndirectBlock(Block);
}

/*##########################################################################
#
#   Name       : TExtScan::TExtScan
#
#   Purpose....: Directory scan constructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtScan::TExtScan(TExtVol *Vol)
  : FMap(Vol)
{
    FVol = Vol;
    FBuf = 0;
    FValid = false;
    FBad = false;
    FPos = 0;
    FBlock = 0;
    FBlockCount = 0;
}

/*##########################################################################
#
#   Name       : TExtScan::~TExtScan
#
#   Purpose....: Directory scan destructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtScan::~TExtScan()
{
    if (FBuf)
        delete[] FBuf;
}

/*##########################################################################
#
#   Name       : TExtScan::Init
#
#   Purpose....: Setup from inode
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtScan::Init(struct TExtInode *Data)
{
    FBlockCount = FVol->GetSize(Data) / FVol->BlockSize;
    FBuf = new char[FVol->BlockSize];

    if (!FMap.Init(Data))
        FBad = true;

    return !FBad;
}

/*##########################################################################
#
#   Name       : TExtScan::IsBad
#
#   Purpose....: Check if part of the directory couldn't be read
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtScan::IsBad()
{
    return FBad;
}

/*##########################################################################
#
#   Name       : TExtScan::GetNext
#
#   Purpose....: Get next entry
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtScan::GetNext(unsigned int *Inode, char *Name)
{
    struct TExtDirEntry *Entry;
    long long Block;
    int Len;

    for (;;)
    {
        if (!FValid)
        {
            if (FBlock >= FBlockCount)
                return false;

            Block = FMap.GetBlock(FBlock);
            FBlock++;

            if (Block == EXT_HOLE)
                continue;

            if (!FVol->ReadBlock(Block, FBuf))
            {
                // The size might be wrong too, so don't try the rest

                FBad = true;
                FBlockCount = 0;
                return false;
            }

            FPos = 0;
            FValid = true;
        }

        Entry = (struct TExtDirEntry *)(FBuf + FPos);
        Len = Entry->RecLen;

        if (Len < 8 || (Len & 3) || FPos + Len > FVol->BlockSize || Entry->NameLen + 8 > Len)
        {
            FBad = true;
            FValid = false;
            continue;
        }

        FPos += Len;
        if (FPos + 8 > FVol->BlockSize)
            FValid = false;

        // Index blocks and checksums look like unused entries

        if (Entry->Inode && Entry->NameLen)
        {
            memcpy(Name, Entry->Name, Entry->NameLen);
            Name[Entry->NameLen] = 0;
            *Inode = Entry->Inode;
            return true;
        }
    }
}
