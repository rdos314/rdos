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
# extdir.cpp
# Ext directory class
#
########################################################################*/

#include <stdio.h>
#include <string.h>
#include <rdos.h>
#include "extdir.h"

// 2000-01-01 in seconds from 1970-01-01

#define SECONDS_2000    946684800

/*##########################################################################
#
#   Name       : DecodeTime
#
#   Purpose....: Convert from seconds since 1970. The upper two bits are in extra
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
static unsigned long long DecodeTime(unsigned int Time, unsigned int Extra)
{
    long long sec = (int)Time;
    long long hour;
    long long msb;
    unsigned long lsb;
    int rest;

    if (Time == 0 && Extra == 0)
        return 0;

    sec += (long long)(Extra & 3) << 32;
    sec -= SECONDS_2000;

    hour = sec / 3600;
    rest = (int)(sec % 3600);
    if (rest < 0)
    {
        rest += 3600;
        hour--;
    }

    // Upper part is hours, and lower part is part of hour

    msb = RdosCodeMsbTics(2000, 1, 1, 0);
    msb += hour;
    lsb = RdosCodeLsbTics(rest / 60, rest % 60, 0, 0);

    return ((unsigned long long)msb << 32) + lsb + 1193 / 2;
}

/*##########################################################################
#
#   Name       : TExtDir::TExtDir
#
#   Purpose....: Ext dir constructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtDir::TExtDir(TExtVol *Vol, TDir *ParentDir, int ParentIndex, unsigned int DirInode)
  : TDir(ParentDir, ParentIndex)
{
    FVol = Vol;

    Load(DirInode);
}

/*##########################################################################
#
#   Name       : TExtDir::~TExtDir
#
#   Purpose....: Ext dir destructor
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
TExtDir::~TExtDir()
{
}

/*##########################################################################
#
#   Name       : TExtDir::Add
#
#   Purpose....: Add entry
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
void TExtDir::Add(const char *Name, unsigned int Inode, struct TExtInode *Data)
{
    struct RdosDirEntry *entry;

    Section.Enter();

    entry = TDir::Add(Name, Inode);

    if (Data->CreateTime)
        entry->CreateTime = DecodeTime(Data->CreateTime, Data->CreateTimeExtra);
    else
        entry->CreateTime = DecodeTime(Data->ChangeTime, Data->ChangeTimeExtra);

    entry->ModifyTime = DecodeTime(Data->ModifyTime, Data->ModifyTimeExtra);
    entry->AccessTime = DecodeTime(Data->AccessTime, Data->AccessTimeExtra);

    if ((Data->Mode & EXT_MODE_TYPE) == EXT_MODE_DIR)
        entry->Attrib = FILE_ATTRIBUTE_DIRECTORY;
    else
    {
        entry->Attrib = FILE_ATTRIBUTE_READONLY;
        entry->Size = FVol->GetSize(Data);
    }

    entry->Flags = DIR_FLAG_READ_ONLY;
    entry->Uid = Data->UidLo + (Data->UidHi << 16);
    entry->Gid = Data->GidLo + (Data->GidHi << 16);

    Section.Leave();
}

/*##########################################################################
#
#   Name       : TExtDir::Load
#
#   Purpose....: Load all entries
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
void TExtDir::Load(unsigned int DirInode)
{
    struct TExtInode Data;
    TExtScan Scan(FVol);
    unsigned int Inode;
    char *Name;
    int Type;
    bool ok = false;

    if (FVol->ReadInode(DirInode, &Data))
        if ((Data.Mode & EXT_MODE_TYPE) == EXT_MODE_DIR && FVol->IsReadable(&Data))
            ok = Scan.Init(&Data);

    if (ok)
    {
        Name = new char[256];

        while (Scan.GetNext(&Inode, Name))
        {
            if (!strcmp(Name, ".") || !strcmp(Name, ".."))
                continue;

            if (!FVol->ReadInode(Inode, &Data))
                continue;

            Type = Data.Mode & EXT_MODE_TYPE;

            // Show links to files as files. Links to directories could be circular, so skip those

            if (Type == EXT_MODE_LINK)
            {
                if (!FVol->FollowLink(DirInode, &Inode, &Data))
                    continue;

                Type = Data.Mode & EXT_MODE_TYPE;
                if (Type == EXT_MODE_DIR)
                    continue;
            }

            if ((Type == EXT_MODE_FILE || Type == EXT_MODE_DIR) && FVol->IsReadable(&Data))
                Add(Name, Inode, &Data);
        }

        delete[] Name;

        ok = !Scan.IsBad();
    }

    if (!ok)
        printf("Cannot read all of directory inode %d\r\n", DirInode);
}

/*##########################################################################
#
#   Name       : TExtDir::UpdateEntry
#
#   Purpose....: Update entry, not supported
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtDir::UpdateEntry(struct RdosDirEntry *direntry, struct RdosFileInfo *fileinfo)
{
    return false;
}

/*##########################################################################
#
#   Name       : TExtDir::DeleteEntry
#
#   Purpose....: Delete entry, not supported
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
bool TExtDir::DeleteEntry(struct RdosDirEntry *direntry)
{
    return false;
}
