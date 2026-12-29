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
# ext.cpp
# Ext file system server
#
########################################################################*/

#include <rdos.h>
#include <serv.h>
#include <stdio.h>
#include <stdlib.h>

#include "extfs.h"

bool Started = false;
TExtFs *Fs = 0;

/*##########################################################################
#
#   Name       : StartFs
#
#   Purpose....: Start filesystem
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
void StartFs(TPartServer *Server)
{
    TExtPart *Vol;

    Fs = 0;
    Started = true;

    Vol = new TExtPart(Server);

    if (Vol->Init())
        Fs = new TExtFs(Server, Vol);
    else
        delete Vol;
}

/*##########################################################################
#
#   Name       : FormatFs
#
#   Purpose....: Format filesystem, not supported
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
int FormatFs(TPartServer *Server)
{
    Fs = 0;
    Started = true;
    return false;
}

/*##########################################################################
#
#   Name       : main
#
#   Purpose....:
#
#   In params..: *
#   Out params.: *
#   Returns....: *
#
##########################################################################*/
int main(int argc, char **argv)
{
    TPartServer *Server;

    if (argc >= 4)
    {
        Server = new TPartServer;
        Server->OnStart = StartFs;
        Server->OnFormat = FormatFs;

        while (!Started)
            if (!Server->WaitForMsg())
                break;

        if (Fs)
            Fs->Run();

        Server->Disable();

        if (Fs)
            delete Fs;

        delete Server;
    }
    return 0;
}
