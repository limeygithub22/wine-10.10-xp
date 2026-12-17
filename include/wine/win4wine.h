/*
 * Opt-in check for the external shell (win4wine-inspired)
 *
 * Changes for the external shell apply only to processes that have
 * WIN4WINE_EXTERNAL_SHELL in their environment, so ordinary Wine
 * applications keep Wine's behaviour. Unix libraries read the Unix
 * environment, PE modules (ntdll through Rtl) the process environment.
 *
 * WIN4WINE_SHELL names the session's shell when it is not XP's: win7,
 * reactos or win2k (in any case). win4wine_shell() gives it, or
 * WIN4WINE_SHELL_NONE without the opt-in.
 */

#ifndef __WINE_WINE_WIN4WINE_H
#define __WINE_WINE_WIN4WINE_H

enum win4wine_shell
{
    WIN4WINE_SHELL_NONE,     /* not an external shell session */
    WIN4WINE_SHELL_XP,       /* no WIN4WINE_SHELL */
    WIN4WINE_SHELL_WIN7,
    WIN4WINE_SHELL_REACTOS,
    WIN4WINE_SHELL_WIN2K,
    WIN4WINE_SHELL_OTHER,
};

/* NAME is WIN4WINE_SHELL's value, LEN characters */
#define WIN4WINE_SHELL_KIND(name, len) \
    (win4wine_shell_name_is( (name), (len), "win7" ) ? WIN4WINE_SHELL_WIN7 : \
     win4wine_shell_name_is( (name), (len), "reactos" ) ? WIN4WINE_SHELL_REACTOS : \
     win4wine_shell_name_is( (name), (len), "win2k" ) ? WIN4WINE_SHELL_WIN2K : WIN4WINE_SHELL_OTHER)

#ifdef WINE_UNIX_LIB

#include <stdlib.h>
#include <string.h>

static inline int win4wine_external_shell(void)
{
    return getenv( "WIN4WINE_EXTERNAL_SHELL" ) != NULL;
}

static inline int win4wine_shell_name_is( const char *name, size_t len, const char *expected )
{
    return len == strlen( expected ) && !strncasecmp( name, expected, len );
}

static inline enum win4wine_shell win4wine_shell(void)
{
    static int kind = -1;

    if (!win4wine_external_shell()) return WIN4WINE_SHELL_NONE;
    if (kind < 0)
    {
        const char *name = getenv( "WIN4WINE_SHELL" );
        kind = name ? WIN4WINE_SHELL_KIND( name, strlen( name ) ) : WIN4WINE_SHELL_XP;
    }
    return kind;
}

#else

#include "winternl.h"
#include "ntstatus.h"

static inline int win4wine_shell_name_is( const WCHAR *name, unsigned int len, const char *expected )
{
    unsigned int i;

    for (i = 0; i < len && expected[i]; i++)
        if ((name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 'a' - 'A' : name[i]) != (unsigned char)expected[i])
            return 0;
    return i == len && !expected[i];
}

static inline int win4wine_external_shell(void)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING( L"WIN4WINE_EXTERNAL_SHELL" ), value = { 0 };
    return RtlQueryEnvironmentVariable_U( NULL, &name, &value ) != STATUS_VARIABLE_NOT_FOUND;
}

static inline enum win4wine_shell win4wine_shell(void)
{
    static int kind = -1;

    if (!win4wine_external_shell()) return WIN4WINE_SHELL_NONE;
    if (kind < 0)
    {
        UNICODE_STRING name = RTL_CONSTANT_STRING( L"WIN4WINE_SHELL" ), value;
        WCHAR buffer[16];
        NTSTATUS status;

        value.Buffer = buffer;
        value.Length = 0;
        value.MaximumLength = sizeof(buffer);
        status = RtlQueryEnvironmentVariable_U( NULL, &name, &value );
        if (status == STATUS_VARIABLE_NOT_FOUND) kind = WIN4WINE_SHELL_XP;
        else if (status) kind = WIN4WINE_SHELL_OTHER;
        else kind = WIN4WINE_SHELL_KIND( buffer, value.Length / sizeof(WCHAR) );
    }
    return kind;
}

#endif

#endif  /* __WINE_WINE_WIN4WINE_H */
