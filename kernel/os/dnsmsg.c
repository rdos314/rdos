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
# dnsmsg.c
# DNS message helpers, shared by DNS and mDNS
#
########################################################################*/

#include <string.h>

#include "dnsmsg.h"

#define DNS_MAX_POINTERS    16

/*##########################################################################
#
#   Name       : DnsGet16
#
#   Purpose....: Read big-endian 16-bit value
#
##########################################################################*/
int DnsGet16(const unsigned char *p)
{
    return (p[0] << 8) | p[1];
}

/*##########################################################################
#
#   Name       : DnsPut16
#
#   Purpose....: Write big-endian 16-bit value
#
##########################################################################*/
void DnsPut16(unsigned char *p, int val)
{
    p[0] = (unsigned char)(val >> 8);
    p[1] = (unsigned char)val;
}

/*##########################################################################
#
#   Name       : DnsPut32
#
#   Purpose....: Write big-endian 32-bit value
#
##########################################################################*/
void DnsPut32(unsigned char *p, long val)
{
    p[0] = (unsigned char)(val >> 24);
    p[1] = (unsigned char)(val >> 16);
    p[2] = (unsigned char)(val >> 8);
    p[3] = (unsigned char)val;
}

/*##########################################################################
#
#   Name       : DnsEncodeName
#
#   Purpose....: Encode dotted name as DNS labels. A trailing dot
#                is allowed
#
#   Returns....: Size of encoded name, 0 if invalid
#
##########################################################################*/
int DnsEncodeName(unsigned char *buf, const char *name)
{
    unsigned char *start = buf;
    const char *end;
    int len;

    if (strlen(name) > DNS_MAX_NAME)
        return 0;

    while (*name)
    {
        end = name;
        while (*end && *end != '.')
            end++;

        len = end - name;
        if (len == 0 || len > DNS_MAX_LABEL)
            return 0;

        *buf++ = (unsigned char)len;
        memcpy(buf, name, len);
        buf += len;

        name = end;
        if (*name == '.')
            name++;
    }

    if (buf == start)
        return 0;

    *buf++ = 0;
    return buf - start;
}

/*##########################################################################
#
#   Name       : DnsSkipName
#
#   Purpose....: Skip encoded name in DNS message
#
#   Returns....: Position after name, -1 if invalid
#
##########################################################################*/
int DnsSkipName(const unsigned char *msg, int size, int pos)
{
    int len;

    while (pos < size)
    {
        len = msg[pos];

        if ((len & 0xC0) == 0xC0)
        {
            if (pos + 2 > size)
                return -1;
            return pos + 2;
        }

        if (len & 0xC0)
            return -1;

        if (len == 0)
            return pos + 1;

        pos += len + 1;
    }
    return -1;
}

/*##########################################################################
#
#   Name       : DnsReadName
#
#   Purpose....: Decode (possibly compressed) name in DNS message
#
#   Returns....: Length of dotted name, -1 if invalid or too long
#
##########################################################################*/
int DnsReadName(const unsigned char *msg, int size, int pos, char *buf, int bufsize)
{
    int out = 0;
    int pointers = 0;
    int len;

    for (;;)
    {
        if (pos >= size)
            return -1;

        len = msg[pos];

        if ((len & 0xC0) == 0xC0)
        {
            if (pos + 2 > size || ++pointers > DNS_MAX_POINTERS)
                return -1;
            pos = ((len & 0x3F) << 8) | msg[pos + 1];
            continue;
        }

        if (len & 0xC0)
            return -1;

        if (len == 0)
            break;

        if (pos + 1 + len > size)
            return -1;

        if (out)
        {
            if (out + 1 >= bufsize)
                return -1;
            buf[out++] = '.';
        }

        if (out + len >= bufsize)
            return -1;

        memcpy(buf + out, msg + pos + 1, len);
        out += len;
        pos += len + 1;
    }

    if (out >= bufsize)
        return -1;

    buf[out] = 0;
    return out;
}

/*##########################################################################
#
#   Name       : DnsSameName
#
#   Purpose....: Compare names, ignoring ASCII case
#
##########################################################################*/
int DnsSameName(const char *name1, const char *name2)
{
    char ch1;
    char ch2;

    for (;;)
    {
        ch1 = *name1++;
        ch2 = *name2++;

        if (ch1 >= 'a' && ch1 <= 'z')
            ch1 = (char)(ch1 - 'a' + 'A');

        if (ch2 >= 'a' && ch2 <= 'z')
            ch2 = (char)(ch2 - 'a' + 'A');

        if (ch1 != ch2)
            return 0;

        if (!ch1)
            return 1;
    }
}

/*##########################################################################
#
#   Name       : AppendNum
#
#   Purpose....: Append decimal number 0..255 and a dot
#
##########################################################################*/
static char *AppendNum(char *p, int val)
{
    if (val >= 100)
        *p++ = (char)('0' + val / 100);

    if (val >= 10)
        *p++ = (char)('0' + val / 10 % 10);

    *p++ = (char)('0' + val % 10);
    *p++ = '.';
    return p;
}

/*##########################################################################
#
#   Name       : DnsReverseName
#
#   Purpose....: Build d.c.b.a.in-addr.arpa name for IP address
#                (buf must hold DNS_REVERSE_SIZE bytes)
#
##########################################################################*/
void DnsReverseName(long ip, char *buf)
{
    const unsigned char *octet = (const unsigned char *)&ip;

    buf = AppendNum(buf, octet[3]);
    buf = AppendNum(buf, octet[2]);
    buf = AppendNum(buf, octet[1]);
    buf = AppendNum(buf, octet[0]);
    strcpy(buf, "in-addr.arpa");
}
