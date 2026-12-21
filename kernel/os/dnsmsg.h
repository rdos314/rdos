/*#######################################################################
# RDOS operating system
# Copyright (C) 1988-2026, Leif Ekblad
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
# dnsmsg.h
# DNS message helpers, shared by DNS and mDNS
#
########################################################################*/

#ifndef _DNSMSG_H
#define _DNSMSG_H

#define DNS_FLAG_RESPONSE   0x8000
#define DNS_FLAG_OPCODE     0x7800
#define DNS_FLAG_AUTHORITY  0x0400
#define DNS_FLAG_TRUNCATED  0x0200
#define DNS_FLAG_RECURSION  0x0100
#define DNS_FLAG_RCODE      0x000F

#define DNS_TYPE_A          1
#define DNS_TYPE_PTR        12
#define DNS_TYPE_TXT        16
#define DNS_TYPE_SRV        33
#define DNS_TYPE_NSEC       47
#define DNS_TYPE_ANY        255

#define DNS_CLASS_IN        1
#define DNS_CLASS_ANY       255
#define DNS_CLASS_MASK      0x7FFF      /* mDNS uses the top bit as a flag */
#define DNS_CLASS_FLAG      0x8000

#define DNS_MAX_NAME        253
#define DNS_MAX_LABEL       63

#define DNS_REVERSE_SIZE    32

/* all fields are in network byte order */

struct TDnsHeader
{
    unsigned short Id;
    unsigned short Flags;
    unsigned short QdCount;
    unsigned short AnCount;
    unsigned short NsCount;
    unsigned short ArCount;
};

int DnsGet16(const unsigned char *p);
void DnsPut16(unsigned char *p, int val);
void DnsPut32(unsigned char *p, long val);

int DnsEncodeName(unsigned char *buf, const char *name);
int DnsSkipName(const unsigned char *msg, int size, int pos);
int DnsReadName(const unsigned char *msg, int size, int pos, char *buf, int bufsize);
int DnsSameName(const char *name1, const char *name2);
void DnsReverseName(long ip, char *buf);

#endif
