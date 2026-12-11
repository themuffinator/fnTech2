#ifndef HEADER_CURL_CONFIG_H
#define HEADER_CURL_CONFIG_H

/* Windows configuration for Meson builds (MSVC and MinGW) */

#define HAVE_FCNTL_H 1
#define HAVE_IO_H 1
#define HAVE_LOCALE_H 1
#define HAVE_STDBOOL_H 1
#define HAVE_BOOL_T 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_SYS_UTIME_H 1

#define HAVE_CLOSESOCKET 1
#define HAVE_FREEADDRINFO 1
#define HAVE_GETADDRINFO 1
#define HAVE_GETADDRINFO_THREADSAFE 1
#define HAVE_GETHOSTNAME 1
#define HAVE_GETPEERNAME 1
#define HAVE_GETSOCKNAME 1
#define HAVE_IOCTLSOCKET 1
#define HAVE_IOCTLSOCKET_FIONBIO 1
#define HAVE_SETLOCALE 1
#define HAVE_SOCKET 1
#define HAVE_UTIME 1
#define HAVE_RECV 1
#define RECV_TYPE_ARG1 SOCKET
#define RECV_TYPE_ARG2 char *
#define RECV_TYPE_ARG3 int
#define RECV_TYPE_ARG4 int
#define RECV_TYPE_RETV int
#define HAVE_SEND 1
#define SEND_TYPE_ARG1 SOCKET
#define SEND_TYPE_ARG2 char *
#define SEND_TYPE_ARG3 int
#define SEND_TYPE_ARG4 int
#define SEND_TYPE_RETV int
#define HAVE_SIGNAL 1

#define SIZEOF_INT 4
#define SIZEOF_LONG 4
#ifdef _WIN64
#  define SIZEOF_SIZE_T 8
#  ifdef _MSC_VER
#    define ssize_t __int64
#  endif
#else
#  define SIZEOF_SIZE_T 4
#  ifdef _MSC_VER
#    define ssize_t int
#  endif
#endif
#define SIZEOF_CURL_OFF_T 8
#ifndef _USE_32BIT_TIME_T
#  define SIZEOF_TIME_T 8
#else
#  define SIZEOF_TIME_T 4
#endif
#define SIZEOF_OFF_T 4

#define HAVE_STRUCT_SOCKADDR_STORAGE 1
#define HAVE_STRUCT_TIMEVAL 1
#define HAVE_SOCKADDR_IN6_SIN6_SCOPE_ID 1

#if !defined(USE_RESOLV_THREADED) && !defined(USE_SYNC_DNS)
#  define USE_RESOLV_THREADED 1
#endif

#define CURL_DISABLE_LDAP 1
#define CURL_DISABLE_LDAPS 1
#define USE_UNIX_SOCKETS 1

#ifndef CURL_OS
#  if defined(_M_IX86) || defined(__i386__)
#    define CURL_OS "i386-pc-win32"
#  elif defined(_M_X64) || defined(__x86_64__)
#    define CURL_OS "x86_64-pc-win32"
#  elif defined(_M_ARM64) || defined(__aarch64__)
#    define CURL_OS "aarch64-pc-win32"
#  else
#    define CURL_OS "unknown-pc-win32"
#  endif
#endif

#endif /* HEADER_CURL_CONFIG_H */
