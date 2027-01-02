/*
 * UnixImage
 * GTK3: cc -O2 -o uniximage uniximage.c $(pkg-config --cflags --libs gtk+-3.0) -pthread
 * CLI:  cc -O2 -o uniximage uniximage.c -DCLI_MODE -pthread
 */

#define _GNU_SOURCE
#define _LARGEFILE64_SOURCE
#define _FILE_OFFSET_BITS 64
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif defined(__NetBSD__)
#define _NETBSD_SOURCE 1
#elif defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
#define _BSD_SOURCE 1
#elif defined(__sun)
#define __EXTENSIONS__ 1
#elif defined(_AIX)
#define _ALL_SOURCE 1
#elif defined(__hpux)
#define _HPUX_SOURCE 1
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <sys/utsname.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <time.h>
#include <stdint.h>
#include <stdatomic.h>
#include <inttypes.h>
#include <stdarg.h>
#include <ctype.h>
#include <limits.h>
#include <glob.h>
#include <locale.h>
#include <spawn.h>
#include <poll.h>
#include <pwd.h>
#include <grp.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

#ifndef O_NOFOLLOW
/* Some legacy ports lack this security primitive. Such targets cannot use
 * privileged status channels; raw device safety remains checked via fstat. */
#define O_NOFOLLOW 0
#endif

#if defined(__GNUC__) || defined(__clang__)
#define UI_UNUSED __attribute__((unused))
#else
#define UI_UNUSED
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifndef CLI_MODE
#include <gtk/gtk.h>
#if defined(__APPLE__)
#include <dlfcn.h>
#endif
#endif

#ifdef __linux__
#include <sys/mount.h>
#include <linux/fs.h>
#include <mntent.h>
#include <sys/sysmacros.h>
#endif

#ifdef __APPLE__
#include <sys/sysctl.h>
#include <sys/disk.h>
#include <sys/mount.h>
#endif

#if defined(__FreeBSD__)
#include <sys/sysctl.h>
#include <sys/disk.h>
#include <sys/mount.h>
#endif

#if defined(__DragonFly__)
#include <sys/sysctl.h>
#include <sys/diskslice.h>
#include <sys/mount.h>
#endif

#if defined(__OpenBSD__)
#include <sys/sysctl.h>
#include <sys/disklabel.h>
#include <sys/dkio.h>
#include <sys/mount.h>
#include <sys/scsiio.h>
#include <sys/swap.h>
#endif

#if defined(__NetBSD__)
#include <sys/sysctl.h>
#include <sys/disk.h>
#include <sys/disklabel.h>
#include <sys/dkio.h>
#include <sys/mount.h>
#include <sys/statvfs.h>
#include <sys/swap.h>
#endif
/* Experimental discovery-only platforms. */
#ifdef __sun
#include <sys/dkio.h>
#include <sys/vtoc.h>
#include <sys/mnttab.h>
#endif

#ifdef _AIX
#include <sys/devinfo.h>
#endif

#ifdef __hpux
#include <sys/diskio.h>
#endif

#ifndef VERSION
#define VERSION "2.7.0"
#endif
#define PROGRAM_NAME "UnixImage"
#define MAX_DEVICES 64
#define MAX_PATH_LEN 4096
#define DEFAULT_BLOCK_SIZE (8 * 1024 * 1024)
#define MIN_BLOCK_SIZE (512)
#define MAX_BLOCK_SIZE (64 * 1024 * 1024)
#define STATUS_UPDATE_NS 200000000L
#define STATUS_CANCEL_OFFSET 4096
/* Never open a predictable global temporary file as root. */

typedef enum {
    OS_UNKNOWN = 0,
    OS_LINUX,
    OS_MACOS,
    OS_FREEBSD,
    OS_OPENBSD,
    OS_NETBSD,
    OS_DRAGONFLY,
    OS_SOLARIS,
    OS_ILLUMOS,
    OS_AIX,
    OS_HPUX,
    OS_IRIX,
    OS_TRU64,
    OS_SCO,
    OS_QNX,
    OS_MINIX,
    OS_HAIKU,
    OS_GNU_HURD,
    OS_MIDNIGHTBSD,
    OS_HARDENEDBSD,
    OS_GHOSTBSD,
    OS_TRUEOS,
    OS_REDOX,
    OS_SERENITY
} os_type_t;

typedef enum {
    IMG_UNKNOWN = 0,
    IMG_ISO,
    IMG_RAW,
    IMG_IMG,
    IMG_DMG,
    IMG_VHD,
    IMG_VHDX,
    IMG_VDI,
    IMG_VMDK,
    IMG_QCOW,
    IMG_QCOW2,
    IMG_XZ,
    IMG_GZ,
    IMG_BZ2,
    IMG_ZSTD,
    IMG_LZ4,
    IMG_ZIP,
    IMG_WIM
} image_type_t;

typedef enum {
    STATE_IDLE = 0,
    STATE_PREPARING,
    STATE_UNMOUNTING,
    STATE_WRITING,
    STATE_SYNCING,
    STATE_VERIFYING,
    STATE_COMPLETE,
    STATE_ERROR,
    STATE_CANCELLED
} write_state_t;

typedef enum {
    DEVICE_REMOVABILITY_UNKNOWN = 0,
    DEVICE_REMOVABLE,
    DEVICE_LIKELY_REMOVABLE,
    DEVICE_FIXED,
    DEVICE_LIKELY_FIXED
} device_removability_t;

enum removable_evidence {
    REMOVAL_MEDIA_FLAG           = 1u << 0,
    REMOVAL_EXTERNAL_LOCATION    = 1u << 1,
    REMOVAL_FIXED_LOCATION       = 1u << 2,
    REMOVAL_SD_MEDIA             = 1u << 3,
    REMOVAL_MMC_MEDIA            = 1u << 4,
    REMOVAL_EXTERNAL_TRANSPORT   = 1u << 5,
    REMOVAL_FIXED_TRANSPORT      = 1u << 6,
    REMOVAL_CARD_READER_HINT     = 1u << 7,
    REMOVAL_PORTABLE_DEVICE_HINT = 1u << 8,
    REMOVAL_VIRTUAL_TRANSPORT    = 1u << 9,
    REMOVAL_BRIDGED_TRANSPORT    = 1u << 10
};

typedef struct {
    char path[MAX_PATH_LEN];
    char name[256];
    char model[256];
    char serial[128];
    char vendor[128];
    char bus[64];
    uint64_t size;
    uint32_t sector_size;
    uint64_t node_inode;
    uint64_t node_rdev;
    uint64_t disk_sequence;
    unsigned removal_evidence;
    device_removability_t removability;
    const char *removability_reason;
    int readonly;
    int mounted;
    char mount_point[MAX_PATH_LEN];
} device_t;

typedef struct {
    char path[MAX_PATH_LEN];
    char name[256];
    uint64_t size;
    image_type_t type;
    int compressed;
    int is_windows;
    struct stat source_stat;
} image_info_t;

typedef enum {
    PARTscheme_AUTO,
    PARTscheme_MBR,
    PARTscheme_GPT
} partition_scheme_t;

typedef enum {
    WRITE_MODE_RAW,
    WRITE_MODE_WINDOWS
} write_mode_t;

typedef struct {
    write_state_t state;
    uint64_t bytes_written;
    uint64_t bytes_total;
    double progress;
    double speed;
    time_t start_time;
    time_t eta;
    struct timespec mono_start;
    struct timespec mono_last_status;
    char message[512];
    int error_code;
    atomic_int cancelled;
    int verify;
    int sync_writes;
    size_t block_size;
    partition_scheme_t partition_scheme;
    write_mode_t mode;
} write_context_t;

#ifndef CLI_MODE
typedef struct {
    char image_path[MAX_PATH_LEN];
    char device_path[MAX_PATH_LEN];
    char status_file[MAX_PATH_LEN];
    char last_output[1024];
    int verify;
    int sync_writes;
    int windows;
    partition_scheme_t partition_scheme;
    size_t block_size;
    int result;
    int status_seen;
    int final_state;
    int status_descriptor;
    int cancel_requested;
    char target_identity[128];
    char image_identity[192];
    guint poll_id;
} privileged_write_job_t;

#endif

typedef struct {
    device_t devices[MAX_DEVICES];
    int device_count;
    image_info_t image;
    device_t *selected_device;
    write_context_t ctx;
    pthread_t write_thread;
    pthread_mutex_t mutex;
    atomic_int running;
    os_type_t os;
    char os_name[64];
    char os_version[128];
    int is_root;
    int sudo_mode;
    FILE *log_file;
#ifndef CLI_MODE
    GtkWidget *window;
    GtkWidget *browse_button;
    GtkWidget *refresh_button;
    int devices_probing;
    int device_scan_failed;
    GtkWidget *image_entry;
    GtkWidget *device_list;
    GtkWidget *progress_bar;
    GtkWidget *status_label;
    GtkWidget *speed_label;
    GtkWidget *eta_label;
    GtkWidget *write_button;
    GtkWidget *cancel_button;
    GtkWidget *verify_check;
    GtkWidget *sync_check;
    GtkWidget *blocksize_combo;
    GtkWidget *partition_combo;
    GtkWidget *bootable_check;
    GtkListStore *device_store;
    guint timer_id;
    uint64_t image_probe_generation;
    uint64_t device_probe_generation;
    int image_probing;
    int chooser_open;
    int setting_image_entry;
    GCancellable *image_cancellable;
    char image_error[512];
    privileged_write_job_t *privileged_job;
#endif
} app_t;

static app_t app;
#ifndef CLI_MODE
static GtkApplication *gui_application;
#endif
static char app_exe_path[MAX_PATH_LEN];
static char status_file_path[MAX_PATH_LEN];
static int status_fd = -1;
static int cli_force_windows = 0, cli_force_raw = 0;
static const char *cli_expected_target = NULL, *cli_expected_image = NULL;
static const char *cli_windows_tool_path = NULL;
static volatile sig_atomic_t signal_received = 0;

void log_message(const char *level, const char *fmt, ...) {
    va_list args;
    time_t now;
    struct tm *tm_info;
    char timestamp[32];
    
    time(&now);
    struct tm tm_buf;
    tm_info = localtime_r(&now, &tm_buf);
    if (tm_info) strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", tm_info);
    else snprintf(timestamp, sizeof(timestamp), "unknown-time");
    
    va_start(args, fmt);
    
    if (app.log_file) {
        fprintf(app.log_file, "[%s] [%s] ", timestamp, level);
        vfprintf(app.log_file, fmt, args);
        fprintf(app.log_file, "\n");
        fflush(app.log_file);
    }
    
    va_end(args);
    
    va_start(args, fmt);
    if (strcmp(level, "ERROR") == 0) {
        fprintf(stderr, "[%s] ", level);
        vfprintf(stderr, fmt, args);
        fprintf(stderr, "\n");
    }
    va_end(args);
}

/* The privileged process accepts *only an already existing* single-link regular
 * status file belonging to its invoking user. The opened descriptor is retained
 * for the lifetime of the write, eliminating path swap, symlink and hardlink
 * clobber attacks during progress reporting. */
static int open_status_channel(const char *path) {
    if (!path || path[0] != '/' || !O_NOFOLLOW) { errno = ENOTSUP; return -1; }
    int flags = O_RDWR | O_CLOEXEC | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        close(fd); errno = EACCES; return -1;
    }
    uid_t allowed_uid = getuid();
    if (geteuid() == 0) {
        const char *uid_env = getenv("SUDO_UID");
        if (!uid_env) uid_env = getenv("PKEXEC_UID");
        if (uid_env && *uid_env) {
            char *end = NULL;
            errno = 0;
            unsigned long long value = strtoull(uid_env, &end, 10);
            if (errno || !end || *end || value > UINT32_MAX) {
                close(fd); errno = EACCES; return -1;
            }
            allowed_uid = (uid_t)value;
        }
    }
    if (st.st_uid != allowed_uid) { close(fd); errno = EACCES; return -1; }
    if (ftruncate(fd, 0) != 0) { close(fd); return -1; }
    return fd;
}

static void write_status_snapshot(const write_context_t *ctx) {
    if (status_fd < 0 || !ctx) return;
    char buf[1200];
    int len = snprintf(buf, sizeof(buf), "%.3f\n%" PRIu64 "\n%" PRIu64 "\n%.3f\n%ld\n%d\n%s\n",
                       ctx->progress, ctx->bytes_written, ctx->bytes_total,
                       ctx->speed, (long)ctx->eta, (int)ctx->state, ctx->message);
    if (len < 0 || (size_t)len >= sizeof(buf)) return;
    struct flock lock = {0};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    lock.l_len = STATUS_CANCEL_OFFSET;
    if (fcntl(status_fd, F_SETLK, &lock) != 0) return;
    if (lseek(status_fd, 0, SEEK_SET) < 0 || ftruncate(status_fd, 0) != 0) {
        lock.l_type = F_UNLCK; (void)fcntl(status_fd, F_SETLK, &lock); return;
    }
    size_t off = 0;
    while (off < (size_t)len) {
        ssize_t n = write(status_fd, buf + off, (size_t)len - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        off += (size_t)n;
    }
    lock.l_type = F_UNLCK;
    (void)fcntl(status_fd, F_SETLK, &lock);
}

const char *get_os_name(os_type_t os) {
    switch (os) {
        case OS_LINUX: return "Linux";
        case OS_MACOS: return "macOS";
        case OS_FREEBSD: return "FreeBSD";
        case OS_OPENBSD: return "OpenBSD";
        case OS_NETBSD: return "NetBSD";
        case OS_DRAGONFLY: return "DragonFly BSD";
        case OS_SOLARIS: return "Solaris";
        case OS_ILLUMOS: return "illumos";
        case OS_AIX: return "AIX";
        case OS_HPUX: return "HP-UX";
        case OS_IRIX: return "IRIX";
        case OS_TRU64: return "Tru64 UNIX";
        case OS_SCO: return "SCO UnixWare";
        case OS_QNX: return "QNX";
        case OS_MINIX: return "MINIX";
        case OS_HAIKU: return "Haiku";
        case OS_GNU_HURD: return "GNU/Hurd";
        case OS_MIDNIGHTBSD: return "MidnightBSD";
        case OS_HARDENEDBSD: return "HardenedBSD";
        case OS_GHOSTBSD: return "GhostBSD";
        case OS_TRUEOS: return "TrueOS";
        case OS_REDOX: return "Redox";
        case OS_SERENITY: return "SerenityOS";
        default: return "Unknown Unix";
    }
}

os_type_t detect_os(void) {
    struct utsname uts;
    
    if (uname(&uts) != 0) {
        return OS_UNKNOWN;
    }

#if defined(__linux__)
    return OS_LINUX;
#elif defined(__APPLE__) && defined(__MACH__)
    return OS_MACOS;
#elif defined(__FreeBSD__)
    if (strstr(uts.version, "MidnightBSD") != NULL) return OS_MIDNIGHTBSD;
    if (strstr(uts.version, "HardenedBSD") != NULL) return OS_HARDENEDBSD;
    if (strstr(uts.version, "GhostBSD") != NULL) return OS_GHOSTBSD;
    if (strstr(uts.version, "TrueOS") != NULL) return OS_TRUEOS;
    return OS_FREEBSD;
#elif defined(__OpenBSD__)
    return OS_OPENBSD;
#elif defined(__NetBSD__)
    return OS_NETBSD;
#elif defined(__DragonFly__)
    return OS_DRAGONFLY;
#elif defined(__sun) || defined(__sun__)
    if (access("/etc/os-release", F_OK) == 0) {
        FILE *f = fopen("/etc/os-release", "r");
        if (f) {
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                if (strstr(line, "illumos") || strstr(line, "OpenIndiana") ||
                    strstr(line, "SmartOS") || strstr(line, "OmniOS")) {
                    fclose(f);
                    return OS_ILLUMOS;
                }
            }
            fclose(f);
        }
    }
    return OS_SOLARIS;
#elif defined(_AIX)
    return OS_AIX;
#elif defined(__hpux)
    return OS_HPUX;
#elif defined(__sgi)
    return OS_IRIX;
#elif defined(__osf__)
    return OS_TRU64;
#elif defined(_SCO_DS)
    return OS_SCO;
#elif defined(__QNX__)
    return OS_QNX;
#elif defined(__minix)
    return OS_MINIX;
#elif defined(__HAIKU__)
    return OS_HAIKU;
#elif defined(__GNU__)
    return OS_GNU_HURD;
#else
    if (strcmp(uts.sysname, "Linux") == 0) return OS_LINUX;
    if (strcmp(uts.sysname, "Darwin") == 0) return OS_MACOS;
    if (strcmp(uts.sysname, "FreeBSD") == 0) return OS_FREEBSD;
    if (strcmp(uts.sysname, "OpenBSD") == 0) return OS_OPENBSD;
    if (strcmp(uts.sysname, "NetBSD") == 0) return OS_NETBSD;
    if (strcmp(uts.sysname, "DragonFly") == 0) return OS_DRAGONFLY;
    if (strcmp(uts.sysname, "SunOS") == 0) return OS_SOLARIS;
    if (strcmp(uts.sysname, "AIX") == 0) return OS_AIX;
    if (strcmp(uts.sysname, "HP-UX") == 0) return OS_HPUX;
    if (strcmp(uts.sysname, "IRIX") == 0) return OS_IRIX;
    if (strcmp(uts.sysname, "QNX") == 0) return OS_QNX;
    if (strcmp(uts.sysname, "Minix") == 0) return OS_MINIX;
    if (strcmp(uts.sysname, "Haiku") == 0) return OS_HAIKU;
    return OS_UNKNOWN;
#endif
}

static int run_cmdv_capture(const char *const argv[], char *out, size_t out_len);
void get_os_version(char *buf, size_t len) {
    struct utsname uts;
    
    if (uname(&uts) == 0) {
        snprintf(buf, len, "%s %s", uts.sysname, uts.release);
    } else {
        snprintf(buf, len, "Unknown");
    }

#if defined(__linux__)
    FILE *f = fopen("/etc/os-release", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "PRETTY_NAME=", 12) == 0) {
                char *start = strchr(line, '"');
                char *end = strrchr(line, '"');
                if (start && end && end > start) {
                    size_t l = (size_t)(end - start - 1);
                    if (l >= len) l = len - 1;
                    strncpy(buf, start + 1, l);
                    buf[l] = '\0';
                    break;
                }
            }
        }
        fclose(f);
    }
#elif defined(__APPLE__)
    char ver[64] = {0};
    const char *args[] = {"sw_vers", "-productVersion", NULL};
    if (run_cmdv_capture(args, ver, sizeof(ver)) == 0)
        snprintf(buf, len, "macOS %s", ver);
#elif defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
    if (uname(&uts) == 0) {
        snprintf(buf, len, "%s %s", uts.sysname, uts.release);
    }
#endif
}

const char *format_size(uint64_t size, char *buf, size_t len) {
    const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
    int unit = 0;
    double dsize = (double)size;
    
    while (dsize >= 1024.0 && unit < 6) {
        dsize /= 1024.0;
        unit++;
    }
    
    if (unit == 0) {
        snprintf(buf, len, "%" PRIu64 " B", size);
    } else {
        snprintf(buf, len, "%.2f %s", dsize, units[unit]);
    }
    
    return buf;
}

const char *format_time(time_t seconds, char *buf, size_t len) {
    if (seconds < 0) seconds = 0;
    
    if (seconds < 60) {
        snprintf(buf, len, "%lds", (long)seconds);
    } else if (seconds < 3600) {
        snprintf(buf, len, "%ldm %lds", (long)(seconds / 60), (long)(seconds % 60));
    } else {
        snprintf(buf, len, "%ldh %ldm %lds", 
                 (long)(seconds / 3600), 
                 (long)((seconds % 3600) / 60),
                 (long)(seconds % 60));
    }
    return buf;
}

const char *format_speed(double bytes_per_sec, char *buf, size_t len) {
    if (bytes_per_sec < 0) bytes_per_sec = 0;
    
    if (bytes_per_sec < 1024.0) {
        snprintf(buf, len, "%.0f B/s", bytes_per_sec);
    } else if (bytes_per_sec < 1024.0 * 1024.0) {
        snprintf(buf, len, "%.2f KiB/s", bytes_per_sec / 1024.0);
    } else if (bytes_per_sec < 1024.0 * 1024.0 * 1024.0) {
        snprintf(buf, len, "%.2f MiB/s", bytes_per_sec / (1024.0 * 1024.0));
    } else {
        snprintf(buf, len, "%.2f GiB/s", bytes_per_sec / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

static image_type_t detect_image_type(int fd, const char *path) {
    unsigned char magic[72] = {0};
    ssize_t n;
    do { n = pread(fd, magic, sizeof(magic), 0); } while (n < 0 && errno == EINTR);
    if (n <= 0) return IMG_UNKNOWN;
    if (n >= 8) {
        if (magic[0] == 0x1F && magic[1] == 0x8B) return IMG_GZ;
        if (!memcmp(magic, "\xfd" "7zXZ\0", 6)) return IMG_XZ;
        if (magic[0] == 'B' && magic[1] == 'Z' && magic[2] == 'h') return IMG_BZ2;
        if (!memcmp(magic, "\x28\xB5\x2F\xFD", 4)) return IMG_ZSTD;
        if (!memcmp(magic, "\x04\x22\x4D\x18", 4)) return IMG_LZ4;
        if (magic[0] == 'P' && magic[1] == 'K') return IMG_ZIP;
        if (!memcmp(magic, "vhdxfile", 8)) return IMG_VHDX;
        if (!memcmp(magic, "KDMV", 4)) return IMG_VMDK;
        if (!memcmp(magic, "QFI\xfb", 4)) return IMG_QCOW2;
        if (!memcmp(magic, "MSWIM", 5)) return IMG_WIM;
        if (!memcmp(magic, "WIM\0", 4)) return IMG_WIM;
        if (n >= 68 && !memcmp(magic + 64, "\x7f\x10\xda\xbe", 4)) return IMG_VDI;
    }
    const char *ext = strrchr(path, '.');
    if (!ext) return IMG_RAW;
    ext++;
    if (!strcasecmp(ext, "iso")) return IMG_ISO;
    if (!strcasecmp(ext, "img")) return IMG_IMG;
    if (!strcasecmp(ext, "raw")) return IMG_RAW;
    if (!strcasecmp(ext, "dmg")) return IMG_DMG;
    if (!strcasecmp(ext, "vhd")) return IMG_VHD;
    if (!strcasecmp(ext, "vhdx")) return IMG_VHDX;
    if (!strcasecmp(ext, "vdi")) return IMG_VDI;
    if (!strcasecmp(ext, "vmdk")) return IMG_VMDK;
    if (!strcasecmp(ext, "qcow")) return IMG_QCOW;
    if (!strcasecmp(ext, "qcow2")) return IMG_QCOW2;
    if (!strcasecmp(ext, "xz")) return IMG_XZ;
    if (!strcasecmp(ext, "gz")) return IMG_GZ;
    if (!strcasecmp(ext, "bz2")) return IMG_BZ2;
    if (!strcasecmp(ext, "zst")) return IMG_ZSTD;
    if (!strcasecmp(ext, "lz4")) return IMG_LZ4;
    if (!strcasecmp(ext, "zip")) return IMG_ZIP;
    if (!strcasecmp(ext, "wim") || !strcasecmp(ext, "swm")) return IMG_WIM;
    return IMG_RAW;
}

const char *get_image_type_name(image_type_t type) {
    switch (type) {
        case IMG_ISO: return "ISO 9660";
        case IMG_RAW: return "Raw Image";
        case IMG_IMG: return "Disk Image";
        case IMG_DMG: return "Apple DMG";
        case IMG_VHD: return "VHD";
        case IMG_VHDX: return "VHDX";
        case IMG_VDI: return "VirtualBox VDI";
        case IMG_VMDK: return "VMware VMDK";
        case IMG_QCOW: return "QCOW";
        case IMG_QCOW2: return "QCOW2";
        case IMG_XZ: return "XZ Compressed";
        case IMG_GZ: return "Gzip Compressed";
        case IMG_BZ2: return "Bzip2 Compressed";
        case IMG_ZSTD: return "Zstd Compressed";
        case IMG_LZ4: return "LZ4 Compressed";
        case IMG_ZIP: return "ZIP Archive";
        case IMG_WIM: return "Windows WIM";
        default: return "Unknown";
    }
}

static int writable_image_type(image_type_t type) {
    switch (type) {
        case IMG_ISO: case IMG_IMG: case IMG_RAW:
        case IMG_XZ: case IMG_GZ: case IMG_BZ2: case IMG_ZSTD: case IMG_LZ4:
            return 1;
        default: return 0; /* QCOW, DMG, VHD, archives etc. need conversion first. */
    }
}

int is_compressed_image(image_type_t type) {
    return type == IMG_XZ || type == IMG_GZ || type == IMG_BZ2 || 
           type == IMG_ZSTD || type == IMG_LZ4 || type == IMG_ZIP;
}

static const char *decompressor_tool_for_type(image_type_t type) {
    switch (type) {
        case IMG_XZ: return "xz";
        case IMG_GZ: return "gzip";
        case IMG_BZ2: return "bzip2";
        case IMG_ZSTD: return "zstd";
        case IMG_LZ4: return "lz4";
        default: return NULL;
    }
}

/* Resolve at startup: /proc/self/exe is not available on most Unix systems. */
static void remember_executable_path(const char *arg0) {
    char resolved[MAX_PATH_LEN];
    if (!arg0 || !*arg0) return;
    if (strchr(arg0, '/')) {
        if (realpath(arg0, resolved))
            snprintf(app_exe_path, sizeof(app_exe_path), "%s", resolved);
        return;
    }
    const char *path = getenv("PATH");
    if (!path) path = "/usr/local/bin:/usr/bin:/bin";
    do {
        const char *end = strchr(path, ':');
        size_t len = end ? (size_t)(end - path) : strlen(path);
        char candidate[MAX_PATH_LEN];
        int n = len ? snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)len, path, arg0)
                    : snprintf(candidate, sizeof(candidate), "./%s", arg0);
        if (n > 0 && (size_t)n < sizeof(candidate) &&
            access(candidate, X_OK) == 0 && realpath(candidate, resolved)) {
            snprintf(app_exe_path, sizeof(app_exe_path), "%s", resolved);
            return;
        }
        if (!end) break;
        path = end + 1;
    } while (1);
}

/* External commands run with a fixed, minimal environment and executable
 * paths whose parent directories are owned by root and not writable by others.
 * Never trust a sudo caller's PATH for root-owned disk operations. */
static const char *const command_dirs[] = {
    "/usr/sbin", "/usr/bin", "/sbin", "/bin", "/usr/local/sbin", "/usr/local/bin",
    "/usr/pkg/sbin", "/usr/pkg/bin", "/opt/local/sbin", "/opt/local/bin",
    "/usr/X11R6/bin", "/usr/X11R7/bin", NULL
};
static int root_owned_executable(const char *path) {
    char resolved[PATH_MAX];
    struct stat st;
    if (!realpath(path, resolved) || stat(resolved, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_uid != 0 || (st.st_mode & (S_IWGRP | S_IWOTH)) || access(resolved, X_OK) != 0)
        return 0;
    /* Reject writable ancestors too, including targets of directory symlinks. */
    for (char *end = strrchr(resolved, '/'); end && end != resolved; end = strrchr(resolved, '/')) {
        *end = '\0';
        if (stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != 0 ||
            (st.st_mode & (S_IWGRP | S_IWOTH))) return 0;
    }
    return 1;
}

static int trusted_command(const char *name, char *result, size_t len) {
    if (!name || !*name || strchr(name, '/')) return -1;
    for (int i = 0; command_dirs[i]; ++i) {
        const char *dir = command_dirs[i];
        struct stat st;
        char candidate[PATH_MAX], resolved[PATH_MAX];
        if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != 0 ||
            (st.st_mode & (S_IWGRP | S_IWOTH))) continue;
        if (snprintf(candidate, sizeof(candidate), "%s/%s", dir, name) >= (int)sizeof(candidate)) continue;
        if (realpath(candidate, resolved) && strlen(resolved) < len && root_owned_executable(resolved)) {
            snprintf(result, len, "%s", resolved);
            return 0;
        }
    }
    return -1;
}

static char *const trusted_env[] = {
    "PATH=/usr/sbin:/usr/bin:/sbin:/bin",
    "HOME=/", "LANG=C", "LC_ALL=C", NULL
};

static int make_pipe(int fds[2]) {
    if (pipe(fds) != 0) return -1;
    if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) == 0 &&
        fcntl(fds[1], F_SETFD, FD_CLOEXEC) == 0) return 0;
    int saved = errno;
    close(fds[0]);
    close(fds[1]);
    errno = saved;
    return -1;
}

/* posix_spawn avoids running library code in a forked, multithreaded GTK process. */
static int spawn_redirected(const char *path, const char *const argv[], char *const env[],
                            int input, int output, int error, pid_t *pid) {
    posix_spawn_file_actions_t actions;
    int rc = posix_spawn_file_actions_init(&actions);
    if (rc) { errno = rc; return -1; }
    const int fds[] = {input, output, error};
    for (int i = 0; i < 3 && !rc; i++) {
        if (fds[i] >= 0) rc = posix_spawn_file_actions_adddup2(&actions, fds[i], i);
    }
    if (!rc) rc = posix_spawn(pid, path, &actions, NULL, (char *const *)argv, env);
    posix_spawn_file_actions_destroy(&actions);
    if (rc) { errno = rc; return -1; }
    return 0;
}

/* Capture complete, bounded command output. Only trailing line endings are
 * removed; diskutil and geom use multiple lines to describe each disk. */
static int UI_UNUSED run_cmdv_capture(const char *const argv[], char *out, size_t out_len) {
    if (!out || out_len == 0) { errno = EINVAL; return -1; }
    out[0] = '\0';
    char cmd_path[PATH_MAX];
    if (trusted_command(argv[0], cmd_path, sizeof(cmd_path)) != 0) {
        errno = ENOENT;
        return -1;
    }
    int pipefd[2];
    if (make_pipe(pipefd) != 0) return -1;
    pid_t pid;
    if (spawn_redirected(cmd_path, argv, trusted_env, -1, pipefd[1], -1, &pid) != 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    close(pipefd[1]);

    size_t used = 0;
    int failure = 0;
    char chunk[4096];
    for (;;) {
        ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { failure = errno; break; }
        if (n == 0) break;
        size_t space = out_len - 1 - used;
        size_t copy = (size_t)n < space ? (size_t)n : space;
        memcpy(out + used, chunk, copy);
        used += copy;
        if (copy != (size_t)n) failure = EOVERFLOW;
    }
    close(pipefd[0]);
    while (used > 0 && (out[used - 1] == '\n' || out[used - 1] == '\r')) --used;
    out[used] = '\0';

    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    if (failure) { errno = failure; return -1; }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) { errno = EIO; return -1; }
    return 0;
}

static int UI_UNUSED run_program_quiet(const char *const argv[]) {
    if (!argv || !argv[0]) { errno = EINVAL; return -1; }
    char cmd_path[PATH_MAX];
    if (trusted_command(argv[0], cmd_path, sizeof(cmd_path)) != 0) return -1;
    pid_t pid;
    if (spawn_redirected(cmd_path, argv, trusted_env, -1, -1, -1, &pid) != 0) return -1;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) { if (errno == EINTR) continue; return -1; }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int valid_target_device_path(const char *path) {
    struct stat st;
    if (!path || stat(path, &st) != 0) return 0;
    /* BSD raw disks are character devices; Linux/macOS commonly expose block devices too. */
    return S_ISBLK(st.st_mode) || S_ISCHR(st.st_mode);
}

static int UI_UNUSED is_child_partition_path(const char *device, const char *candidate) {
    size_t n = strlen(device);
    if (!n || strncmp(device, candidate, n) != 0) return 0;
    const char *suffix = candidate + n;
    if (*suffix == 'p' || *suffix == 's') return isdigit((unsigned char)suffix[1]) != 0;
    return isdigit((unsigned char)suffix[0]) && !isdigit((unsigned char)device[n - 1]);
}

static double monotonic_elapsed(const struct timespec *start, const struct timespec *end) {
    return (double)(end->tv_sec - start->tv_sec) +
           (double)(end->tv_nsec - start->tv_nsec) / 1000000000.0;
}

static void write_status_snapshot_throttled(write_context_t *ctx, int force) {
    if (!status_file_path[0] || !ctx) return;
#ifdef CLOCK_MONOTONIC
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        long long ns = (long long)(now.tv_sec - ctx->mono_last_status.tv_sec) * 1000000000LL +
                       (long long)(now.tv_nsec - ctx->mono_last_status.tv_nsec);
        if (!force && ns >= 0 && ns < STATUS_UPDATE_NS) return;
        ctx->mono_last_status = now;
    }
#else
    (void)force;
#endif
    write_status_snapshot(ctx);
}

static int wait_for_reader(pid_t pid, const char *what) {
    if (pid <= 0) return 0;

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        log_message("ERROR", "waitpid failed for %s: %s", what, strerror(errno));
        return -1;
    }

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        log_message("ERROR", "%s failed with status %d", what,
                    WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        return -1;
    }

    return 0;
}

static int start_decompressor(image_type_t type, int image_fd, pid_t *pid_out,
                              const char **mode_out) {
    const char *tool = decompressor_tool_for_type(type);
    if (!tool) { errno = ENOTSUP; return -1; }
    char command[PATH_MAX], sudo_path[PATH_MAX], uid_arg[32];
    const char *args[9] = {tool, "-dc", NULL};
    if (trusted_command(tool, command, sizeof(command)) != 0) {
        /* Some BSD systems supply the corresponding *cat executable. */
        const char *alias = type == IMG_XZ ? "xzcat" : type == IMG_GZ ? "zcat" :
                            type == IMG_BZ2 ? "bzcat" : NULL;
        if (alias && trusted_command(alias, command, sizeof(command)) == 0) {
            args[0] = tool = alias;
            args[1] = NULL;
        } else {
#if defined(__APPLE__)
            /* Homebrew normally belongs to the logged-in administrator. Run its
             * decompressor as that user, even though disk I/O needs root. */
            const char *dirs[] = {"/opt/homebrew/bin", "/usr/local/bin", NULL};
            int found = 0;
            for (int i = 0; dirs[i]; ++i) {
                snprintf(command, sizeof(command), "%s/%s", dirs[i], tool);
                if (access(command, X_OK) == 0) { found = 1; break; }
            }
            if (!found) { errno = ENOENT; return -1; }
            if (geteuid() == 0) {
                const char *uid_text = getenv("SUDO_UID");
                char *end = NULL;
                errno = 0;
                unsigned long uid = uid_text ? strtoul(uid_text, &end, 10) : 0;
                if (!uid || errno || !end || *end || uid > UINT32_MAX ||
                    trusted_command("sudo", sudo_path, sizeof(sudo_path)) != 0) {
                    errno = EACCES;
                    return -1;
                }
                snprintf(uid_arg, sizeof(uid_arg), "#%lu", uid);
                const char *user_args[] = {"sudo", "-n", "-u", uid_arg, "--", command, "-dc", NULL};
                memcpy(args, user_args, sizeof(user_args));
            }
#else
            (void)sudo_path; (void)uid_arg;
            errno = ENOENT;
            return -1;
#endif
        }
    }
    int pipefd[2];
    if (make_pipe(pipefd) != 0) return -1;
    const char *executable = strcmp(args[0], "sudo") == 0 ? sudo_path : command;
    if (spawn_redirected(executable, args, trusted_env, image_fd, pipefd[1], -1, pid_out) != 0) {
        close(pipefd[0]); close(pipefd[1]);
        return -1;
    }
    close(pipefd[1]);
    /* A stalled decompressor must remain cancellable. */
    int flags = fcntl(pipefd[0], F_GETFL);
    if (flags < 0 || fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK) != 0) {
        int saved = errno;
        close(pipefd[0]);
        kill(*pid_out, SIGTERM);
        (void)wait_for_reader(*pid_out, tool);
        *pid_out = -1;
        errno = saved;
        return -1;
    }
    *mode_out = tool;
    return pipefd[0];
}

static int open_image_reader(int image_fd, image_type_t type, pid_t *pid_out, const char **mode_out) {
    *pid_out = -1;
    *mode_out = "raw file";

    if (lseek(image_fd, 0, SEEK_SET) < 0) return -1;
    if (!is_compressed_image(type)) {
        int fd = dup(image_fd);
        if (fd >= 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
            int saved = errno;
            close(fd); errno = saved; return -1;
        }
        return fd;
    }
    return start_decompressor(type, image_fd, pid_out, mode_out);
}

static int close_image_reader(int fd, pid_t pid, const char *mode) {
    int rc = 0;
    if (fd >= 0 && close(fd) != 0) rc = -1;
    if (wait_for_reader(pid, mode) != 0) rc = -1;
    return rc;
}

static void abort_image_reader(int fd, pid_t pid) {
    if (fd >= 0) close(fd);
    if (pid > 0) {
        kill(pid, SIGTERM);
        int status;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
}

/* A GUI process can hold an exclusive lock on a byte beyond the progress
 * data to request cancellation, even while the writer is running as root.
 * The progress record and the cancellation lock occupy disjoint ranges. */
static int write_cancelled(write_context_t *ctx) {
    if (ctx->cancelled || signal_received) return 1;
    if (status_fd >= 0) {
        struct flock lock = {0};
        lock.l_type = F_RDLCK;
        lock.l_whence = SEEK_SET;
        lock.l_start = STATUS_CANCEL_OFFSET;
        lock.l_len = 1;
        if (fcntl(status_fd, F_GETLK, &lock) == 0 && lock.l_type == F_WRLCK) {
            ctx->cancelled = 1;
            return 1;
        }
    }
    return 0;
}

static int buffer_contains_ascii_ci(const unsigned char *haystack, size_t haystack_len,
                                    const char *needle) {
    size_t needle_len = strlen(needle);
    if (!needle_len || haystack_len < needle_len) return 0;
    /* Windows file names in this heuristic are ASCII. Use libc's optimized
     * byte search to skip unrelated data without locale lookups per byte. */
    unsigned char first = (unsigned char)needle[0];
    for (int upper = 0; upper < 2; upper++) {
        unsigned char wanted = upper ? (unsigned char)(first - 'a' + 'A') : first;
        const unsigned char *cursor = haystack;
        const unsigned char *end = haystack + haystack_len - needle_len + 1;
        while (cursor < end) {
            const unsigned char *match = memchr(cursor, wanted, (size_t)(end - cursor));
            if (!match) break;
            size_t j = 1;
            for (; j < needle_len; j++) {
                unsigned char c = match[j];
                if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
                if (c != (unsigned char)needle[j]) break;
            }
            if (j == needle_len) return 1;
            /* Joliet and UDF may encode identifiers as UTF-16. Check the
             * interleaved ASCII bytes as well as ordinary ISO identifiers. */
            if ((size_t)(haystack + haystack_len - match) >= 2 * needle_len - 1) {
                for (j = 1; j < needle_len; ++j) {
                    unsigned char c = match[2 * j];
                    if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
                    if (match[2 * j - 1] != 0 || c != (unsigned char)needle[j]) break;
                }
                if (j == needle_len) return 1;
            }
            cursor = match + 1;
        }
    }
    return 0;
}

static int is_windows_image(int fd, int (*cancelled)(void *), void *cancel_data) {
    /* Heuristic only. Explicit Windows mode is available if an ISO is unusual. */
    const size_t chunk = 1u << 20;
    const size_t overlap = 64;
    const uint64_t limit = 64ULL << 20;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) return -1;
    uint64_t file_size = (uint64_t)st.st_size;
    unsigned char *buf = malloc(chunk + overlap);
    if (!buf) return -1;
    size_t carry = 0;
    uint64_t done = 0;
    int boot_wim = 0, install_image = 0, boot_info = 0;
    int tail = 0;
    while (done < file_size) {
        if (!tail && done >= limit) {
            if (file_size <= limit) break;
            uint64_t tail_start = file_size > (16ULL << 20) ? file_size - (16ULL << 20) : 0;
            if (tail_start > done) { done = tail_start; carry = 0; }
            tail = 1;
        }
        if (cancelled && cancelled(cancel_data)) { free(buf); errno = ECANCELED; return -1; }
        ssize_t n = pread(fd, buf + carry, chunk, (off_t)done);
        if (n < 0) {
            if (errno == EINTR) continue;
            free(buf); return -1;
        }
        if (n == 0) break;
        size_t len = carry + (size_t)n;
        if (!boot_wim) boot_wim = buffer_contains_ascii_ci(buf, len, "boot.wim");
        if (!install_image) install_image = buffer_contains_ascii_ci(buf, len, "install.wim") ||
                                             buffer_contains_ascii_ci(buf, len, "install.esd") ||
                                             buffer_contains_ascii_ci(buf, len, "install.swm");
        if (!boot_info) boot_info = buffer_contains_ascii_ci(buf, len, "bootmgr") ||
                                   buffer_contains_ascii_ci(buf, len, "bootx64.efi") ||
                                   buffer_contains_ascii_ci(buf, len, "bootaa64.efi") ||
                                   buffer_contains_ascii_ci(buf, len, "bootia32.efi");
        if (boot_wim && install_image && boot_info) break;
        done += (uint64_t)n;
        carry = len < overlap ? len : overlap;
        memmove(buf, buf + len - carry, carry);
    }
    free(buf);
    return boot_wim && install_image ? (boot_info ? 3 : 2) : 0;
}

/* Inspect the same regular file descriptor for size, format and ISO metadata.
 * In the GUI this entire function runs outside the GTK main thread. */
static int inspect_image(const char *path, int windows_hint, image_info_t *image,
                         int (*cancelled)(void *), void *cancel_data,
                         char *error, size_t error_len) {
    memset(image, 0, sizeof(*image));
    int fd = -1, result = -1;
    if (!path || !*path || strlen(path) >= sizeof(image->path)) {
        snprintf(error, error_len, "Choose a valid image path");
        return -1;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0 || fstat(fd, &image->source_stat) != 0 ||
        !S_ISREG(image->source_stat.st_mode) || image->source_stat.st_size <= 0) {
        snprintf(error, error_len, "Cannot read image: choose a nonempty regular file");
        goto done;
    }
    image->size = (uint64_t)image->source_stat.st_size;
    image->type = detect_image_type(fd, path);
    image->compressed = is_compressed_image(image->type);
    snprintf(image->path, sizeof(image->path), "%s", path);
    const char *base = strrchr(path, '/');
    snprintf(image->name, sizeof(image->name), "%s", base ? base + 1 : path);
    if (!writable_image_type(image->type)) {
        snprintf(error, error_len, "%s cannot be written directly; use a raw image or ISO",
                 get_image_type_name(image->type));
        goto done;
    }
    if (windows_hint > 0 && image->type != IMG_ISO) {
        snprintf(error, error_len, "Windows installer mode requires an ISO image");
        goto done;
    }
    if (image->type == IMG_ISO) {
        image->is_windows = windows_hint >= 0 ? windows_hint :
                            is_windows_image(fd, cancelled, cancel_data);
        if (image->is_windows < 0) {
            snprintf(error, error_len, "Cannot inspect ISO: %s", strerror(errno));
            goto done;
        }
    }
    error[0] = '\0';
    result = 0;
done:
    if (fd >= 0) close(fd);
    return result;
}




static void set_write_status(write_context_t *ctx, write_state_t state, double progress,
                             const char *fmt, ...) {
    va_list ap;
    pthread_mutex_lock(&app.mutex);
    ctx->state = state;
    if (progress >= 0.0) ctx->progress = progress;
    va_start(ap, fmt);
    vsnprintf(ctx->message, sizeof(ctx->message), fmt, ap);
    va_end(ap);
    pthread_mutex_unlock(&app.mutex);
    write_status_snapshot(ctx);
}

static void set_write_error(write_context_t *ctx, int error, const char *operation) {
    pthread_mutex_lock(&app.mutex);
    ctx->state = STATE_ERROR;
    ctx->error_code = error;
    snprintf(ctx->message, sizeof(ctx->message), "%s: %s", operation, strerror(error));
    pthread_mutex_unlock(&app.mutex);
    write_status_snapshot(ctx);
}

#if defined(__linux__)
static int mount_source_matches_device_linux(const char *device, const char *source) {
    if (!source || !*source) return 0;
    if (strcmp(source, device) == 0) return 1;
    if (strncmp(source, "/dev/", 5) == 0 && is_child_partition_path(device, source)) return 1;
    return 0;
}

/* Resolve target block device through sysfs, not guessed /dev names: this
 * protects roots mounted through dm-crypt/LVM/MD as well as plain partitions.
 * Fail closed when a device cannot be resolved or mount/swap data is unreadable. */
static int linux_dev_matches_recursive(const char *sysdir, dev_t wanted, int depth) {
    if (depth > 12) return -1;
    char path[PATH_MAX];
    struct stat st;
    int n = snprintf(path, sizeof(path), "%s/dev", sysdir);
    if (n <= 0 || (size_t)n >= sizeof(path)) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    unsigned maj = 0, min = 0;
    int ok = fscanf(f, "%u:%u", &maj, &min) == 2;
    fclose(f);
    if (!ok) return -1;
    if (makedev(maj, min) == wanted) return 1;
    const char *folders[] = {"holders", NULL};
    for (int i = 0; folders[i]; ++i) {
        snprintf(path, sizeof(path), "%s/%s", sysdir, folders[i]);
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *entry;
        while ((entry = readdir(d))) {
            if (entry->d_name[0] == '.') continue;
            char child[PATH_MAX];
            snprintf(child, sizeof(child), "/sys/class/block/%s", entry->d_name);
            int found = linux_dev_matches_recursive(child, wanted, depth + 1);
            if (found != 0) { closedir(d); return found; }
        }
        closedir(d);
    }
    /* Partitions are visible as immediate children of the base device symlink. */
    DIR *d = opendir(sysdir);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char child[PATH_MAX], partition_marker[PATH_MAX];
        snprintf(child, sizeof(child), "%s/%s", sysdir, e->d_name);
        if (snprintf(partition_marker, sizeof(partition_marker), "%s/partition", child) >=
            (int)sizeof(partition_marker)) { closedir(d); return -1; }
        if (stat(partition_marker, &st) != 0) continue;
        int found = linux_dev_matches_recursive(child, wanted, depth + 1);
        if (found != 0) { closedir(d); return found; }
    }
    closedir(d);
    return 0;
}

static int linux_target_contains_dev(const char *device, dev_t wanted) {
    struct stat st;
    if (stat(device, &st) != 0 || !S_ISBLK(st.st_mode)) return -1;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "/sys/dev/block/%u:%u", major(st.st_rdev), minor(st.st_rdev));
    return linux_dev_matches_recursive(path, wanted, 0);
}

static int target_has_critical_mount_linux(const char *device) {
    const char *critical[] = {"/", "/boot", "/boot/efi", "/home", "/usr", "/var", NULL};
    for (int i = 0; critical[i]; i++) {
        struct stat st;
        if (stat(critical[i], &st) != 0) continue;
        int found = linux_target_contains_dev(device, st.st_dev);
        if (found != 0) {
            log_message("ERROR", "Cannot prove %s does not contain %s (result %d)", device, critical[i], found);
            return 1;
        }
    }
    FILE *swaps = fopen("/proc/swaps", "r");
    if (!swaps) return 1;
    char line[4096];
    if (!fgets(line, sizeof(line), swaps)) { fclose(swaps); return 1; } /* header */
    while (fgets(line, sizeof(line), swaps)) {
        char path[2048];
        if (sscanf(line, "%2047s", path) != 1 || path[0] != '/') continue;
        struct stat st;
        if (stat(path, &st) != 0) { fclose(swaps); return 1; }
        if (S_ISBLK(st.st_mode)) {
            int found = linux_target_contains_dev(device, st.st_rdev);
            if (found != 0) { fclose(swaps); return 1; }
        } else if (S_ISREG(st.st_mode)) {
            int found = linux_target_contains_dev(device, st.st_dev);
            if (found != 0) { fclose(swaps); return 1; }
        }
    }
    fclose(swaps);
    return 0;
}

/* Linux mountinfo gives st_dev numbers without requiring stat() on every
 * mountpoint.  In particular, root cannot necessarily stat a user's FUSE
 * document portal (/run/user/<uid>/doc), and that is not an unsafe target.
 * See Documentation/filesystems/proc.rst (proc_pid_mountinfo).
 * Fail closed on malformed mount data or unresolved block relationships. */
typedef struct {
    dev_t filesystem_dev;
    char mountpoint[MAX_PATH_LEN];
    char source[MAX_PATH_LEN];
} linux_mountinfo_record_t;

static int linux_unescape_mount_path(const char *in, char *out, size_t capacity) {
    size_t j = 0;
    if (!in || !out || capacity == 0) return -1;
    for (size_t i = 0; in[i] != '\0'; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '\\') {
            if (!in[i+1] || !in[i+2] || !in[i+3]) return -1;
            unsigned char a = (unsigned char)in[i+1];
            unsigned char b = (unsigned char)in[i+2];
            unsigned char d = (unsigned char)in[i+3];
            if (a < '0' || a > '7' || b < '0' || b > '7' || d < '0' || d > '7') return -1;
            c = (unsigned char)(((a-'0') << 6) | ((b-'0') << 3) | (d-'0'));
            if (c == '\0') return -1;
            i += 3;
        }
        if (j+1 >= capacity) return -1;
        out[j++] = (char)c;
    }
    out[j] = '\0';
    return out[0] == '/' ? 0 : -1;
}

static int linux_parse_mountinfo_record(const char *line, linux_mountinfo_record_t *record) {
    unsigned int major_num, minor_num;
    char raw_mount[MAX_PATH_LEN];
    char raw_source[MAX_PATH_LEN];
    const char *separator;
    if (!line || !record) return -1;
    /* Fields: mount_id parent_id major:minor root mountpoint options ... */
    if (sscanf(line, "%*u %*u %u:%u %*s %4095s", &major_num, &minor_num, raw_mount) != 3)
        return -1;
    separator = strstr(line, " - ");
    if (!separator || sscanf(separator+3, "%*s %4095s", raw_source) != 1)
        return -1;
    if (linux_unescape_mount_path(raw_mount, record->mountpoint,
                                  sizeof(record->mountpoint)) != 0) return -1;
    record->filesystem_dev = makedev(major_num, minor_num);
    /* source can be a virtual name, escaped path, or 'none'; it need not
     * be a pathname, and is used only as a conservative backup check. */
    snprintf(record->source, sizeof(record->source), "%s", raw_source);
    return 0;
}

static int linux_mount_belongs_to_target(const char *device,
                                          const linux_mountinfo_record_t *entry) {
    char sys_path[128];
    struct stat st;
    unsigned maj = major(entry->filesystem_dev), min = minor(entry->filesystem_dev);
    int n = snprintf(sys_path, sizeof(sys_path), "/sys/dev/block/%u:%u", maj, min);
    if (n < 0 || (size_t)n >= sizeof(sys_path)) return -1;
    if (stat(sys_path, &st) == 0) {
        if (!S_ISDIR(st.st_mode)) return -1;
        return linux_target_contains_dev(device, entry->filesystem_dev);
    }
    if (errno != ENOENT) return -1;
    /* Non-block-backed mounts (including FUSE, tmpfs, procfs) have no
     * /sys/dev/block entry.  A concrete /dev path matching the target is
     * a reason to err on the side of treating it as related. */
    return mount_source_matches_device_linux(device, entry->source);
}

static int linux_target_mounts(const char *device, char ***names_out, size_t *count_out) {
    FILE *f;
    char *line = NULL;
    size_t line_cap = 0, used = 0, allocated = 0;
    char **names = NULL;
    int result = -1;
    *names_out = NULL;
    *count_out = 0;
    f = fopen("/proc/self/mountinfo", "r");
    if (!f) {
        log_message("ERROR", "Cannot read /proc/self/mountinfo: %s", strerror(errno));
        return -1;
    }
    while (getline(&line, &line_cap, f) != -1) {
        linux_mountinfo_record_t rec;
        if (linux_parse_mountinfo_record(line, &rec) != 0) {
            log_message("ERROR", "Malformed mountinfo entry; refusing unsafe write");
            goto done;
        }
        int belongs = linux_mount_belongs_to_target(device, &rec);
        if (belongs < 0) {
            log_message("ERROR", "Cannot resolve mount relationship: %s", rec.mountpoint);
            goto done;
        }
        if (!belongs) continue;
        if (!strcmp(rec.mountpoint, "/") || !strcmp(rec.mountpoint, "/home") ||
            !strcmp(rec.mountpoint, "/usr") || !strcmp(rec.mountpoint, "/var") ||
            !strcmp(rec.mountpoint, "/boot") || !strcmp(rec.mountpoint, "/boot/efi")) {
            log_message("ERROR", "Refusing to unmount critical system mount: %s", rec.mountpoint);
            goto done;
        }
        if (used == allocated) {
            if (allocated >= 4096) {
                log_message("ERROR", "Too many target mounts; refusing unsafe write");
                goto done;
            }
            size_t grown = allocated ? allocated*2 : 16;
            char **tmp = realloc(names, grown * sizeof(*tmp));
            if (!tmp) goto done;
            names = tmp;
            allocated = grown;
        }
        names[used] = strdup(rec.mountpoint);
        if (!names[used]) goto done;
        ++used;
    }
    if (ferror(f)) {
        log_message("ERROR", "Failed reading Linux mount table");
        goto done;
    }
    *names_out = names;
    *count_out = used;
    names = NULL;
    used = 0;
    result = 0;
done:
    for (size_t i = 0; i < used; ++i) free(names[i]);
    free(names);
    free(line);
    fclose(f);
    return result;
}

static int unmount_device_linux_deep(const char *device) {
    char **mountpoints = NULL;
    size_t count = 0;
    if (linux_target_mounts(device, &mountpoints, &count) != 0) return -1;
    int failed = 0;
    /* Deepest paths first so nested target mounts do not obstruct parents. */
    for (size_t n = 0; n < count; ++n) {
        size_t best = count, length = 0;
        for (size_t i = 0; i < count; ++i) {
            if (!mountpoints[i]) continue;
            size_t l = strlen(mountpoints[i]);
            if (best == count || l > length) { best = i; length = l; }
        }
        if (best == count) break;
        const char *args[] = {"umount", "--", mountpoints[best], NULL};
        if (run_program_quiet(args) != 0) failed = 1;
        free(mountpoints[best]);
        mountpoints[best] = NULL;
    }
    free(mountpoints);
    /* Recheck mountinfo after unmount: preserve the fail-closed behavior
     * without touching unrelated mountpoints. */
    mountpoints = NULL;
    count = 0;
    if (linux_target_mounts(device, &mountpoints, &count) != 0) return -1;
    for (size_t i = 0; i < count; ++i) {
        log_message("ERROR", "Target is still mounted at %s", mountpoints[i]);
        free(mountpoints[i]);
        failed = 1;
    }
    free(mountpoints);
    return failed ? -1 : 0;
}

#endif


#if defined(__linux__)
static int linux_block_name_from_path(const char *path, char *out, size_t out_len) {
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    if (!name || !*name || out_len == 0) return -1;

    snprintf(out, out_len, "%s", name);

    size_t len = strlen(out);
    char sysfs_path[512];
    snprintf(sysfs_path, sizeof(sysfs_path), "/sys/block/%s", out);
    if (access(sysfs_path, F_OK) == 0) return 0;

    char *p = strrchr(out, 'p');
    if (p && p > out && isdigit((unsigned char)p[1])) {
        *p = '\0';
        snprintf(sysfs_path, sizeof(sysfs_path), "/sys/block/%s", out);
        if (access(sysfs_path, F_OK) == 0) return 0;
    }

    snprintf(out, out_len, "%s", name);
    len = strlen(out);
    while (len > 0 && isdigit((unsigned char)out[len - 1])) {
        out[--len] = '\0';
    }

    if (len == 0) return -1;
    snprintf(sysfs_path, sizeof(sysfs_path), "/sys/block/%s", out);
    return access(sysfs_path, F_OK) == 0 ? 0 : -1;
}

static uint64_t read_u64_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    unsigned long long value = 0;
    int ok = fscanf(f, "%llu", &value) == 1;
    fclose(f);
    return ok ? (uint64_t)value : 0;
}
#endif

/* Query the actual open disk. Never infer write geometry from a pathname that
 * may have been reused, or from a guessed 512-byte sector size. */
static int get_disk_geometry(int fd, uint64_t *size, uint32_t *sector_size) {
    *size = 0;
    *sector_size = 0;
#if defined(__linux__)
    int sector = 0;
    if (ioctl(fd, BLKSSZGET, &sector) != 0 || sector <= 0) return -1;
    *sector_size = (uint32_t)sector;
    if (ioctl(fd, BLKGETSIZE64, size) != 0) {
        unsigned long sectors;
        if (ioctl(fd, BLKGETSIZE, &sectors) != 0) return -1;
        *size = (uint64_t)sectors * 512ULL;
    }
#elif defined(__APPLE__)
    uint64_t blocks = 0;
    if (ioctl(fd, DKIOCGETBLOCKSIZE, sector_size) != 0 ||
        ioctl(fd, DKIOCGETBLOCKCOUNT, &blocks) != 0 || !*sector_size ||
        blocks > UINT64_MAX / *sector_size) return -1;
    *size = blocks * *sector_size;
#elif defined(__FreeBSD__) || defined(__DragonFly__)
    off_t media_size = 0;
    unsigned int sector = 0;
    if (ioctl(fd, DIOCGMEDIASIZE, &media_size) != 0 || media_size <= 0 ||
        ioctl(fd, DIOCGSECTORSIZE, &sector) != 0) return -1;
    *size = (uint64_t)media_size;
    *sector_size = sector;
#elif defined(__OpenBSD__) || defined(__NetBSD__)
#ifdef DIOCGMEDIASIZE
    off_t media_size = 0;
    if (ioctl(fd, DIOCGMEDIASIZE, &media_size) == 0 && media_size > 0)
        *size = (uint64_t)media_size;
#endif
#ifdef DIOCGSECTORSIZE
    unsigned int sector = 0;
    if (ioctl(fd, DIOCGSECTORSIZE, &sector) == 0) *sector_size = sector;
#endif
    if (!*size || !*sector_size) {
        struct disklabel dl = {0};
        if (ioctl(fd, DIOCGDINFO, &dl) != 0) return -1;
        if (!*sector_size) *sector_size = dl.d_secsize;
        if (!*size) {
#ifdef DL_GETDSIZE
            uint64_t sectors = DL_GETDSIZE(&dl);
#else
            uint64_t sectors = dl.d_secperunit;
#endif
            if (!*sector_size || sectors > UINT64_MAX / *sector_size) return -1;
            *size = sectors * *sector_size;
        }
    }
#elif defined(__sun)
    struct dk_minfo minfo = {0};
    if (ioctl(fd, DKIOCGMEDIAINFO, &minfo) != 0 || !minfo.dki_lbsize ||
        minfo.dki_capacity > UINT64_MAX / minfo.dki_lbsize) return -1;
    *size = (uint64_t)minfo.dki_capacity * minfo.dki_lbsize;
    *sector_size = minfo.dki_lbsize;
#else
    (void)fd;
    errno = ENOTSUP;
    return -1;
#endif
    if (!*size || !*sector_size || *size % *sector_size) { errno = EINVAL; return -1; }
    return 0;
}

uint64_t get_device_size(const char *path) {
#if defined(__linux__)
    char block_name[128];
    if (linux_block_name_from_path(path, block_name, sizeof(block_name)) == 0) {
        char sysfs_path[512];
        snprintf(sysfs_path, sizeof(sysfs_path), "/sys/block/%s/size", block_name);
        uint64_t sectors = read_u64_file(sysfs_path);
        if (sectors > 0 && sectors <= UINT64_MAX / 512) return sectors * 512ULL;
    }
#endif
    uint64_t size = 0;
    uint32_t sector = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd >= 0) {
        if (get_disk_geometry(fd, &size, &sector) != 0) size = 0;
        close(fd);
    }
    return size;
}

uint32_t get_device_sector_size(const char *path) {
#if defined(__linux__)
    char block_name[128];
    if (linux_block_name_from_path(path, block_name, sizeof(block_name)) == 0) {
        char sysfs_path[512];
        snprintf(sysfs_path, sizeof(sysfs_path), "/sys/block/%s/queue/logical_block_size", block_name);
        uint64_t sector = read_u64_file(sysfs_path);
        if (sector > 0 && sector <= UINT32_MAX) return (uint32_t)sector;
    }
#endif
    uint64_t size = 0;
    uint32_t sector = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd >= 0) {
        if (get_disk_geometry(fd, &size, &sector) != 0) sector = 0;
        close(fd);
    }
    return sector;
}

static const char *removability_name(device_removability_t type) {
    switch (type) {
        case DEVICE_REMOVABLE: return "Removable";
        case DEVICE_LIKELY_REMOVABLE: return "Likely removable";
        case DEVICE_FIXED: return "Fixed";
        case DEVICE_LIKELY_FIXED: return "Likely fixed";
        default: return "Unknown";
    }
}

static void set_removability(device_t *dev, device_removability_t type, const char *reason) {
    dev->removability = type;
    dev->removability_reason = reason;
}

/* Match model/vendor words independent of case, spacing and punctuation.
 * Brand, capacity, SSD technology and SCSI device names are ambiguous. */
static void device_model_hints(const device_t *dev, int *portable, int *fixed, int *card) {
    char description[sizeof(dev->model) + sizeof(dev->vendor) + 4];
    snprintf(description, sizeof(description), " %s %s ", dev->vendor, dev->model);
    size_t used = 0;
    for (size_t i = 0; description[i]; ++i) {
        unsigned char ch = (unsigned char)description[i];
        if (isalnum(ch)) description[used++] = (char)tolower(ch);
        else if (used == 0 || description[used - 1] != ' ') description[used++] = ' ';
    }
    if (used && description[used - 1] != ' ') description[used++] = ' ';
    description[used] = '\0';

    const char *const portable_words[] = {
        " usb ", " usb2 ", " usb3 ", " flash drive ", " thumb drive ", " pen drive ",
        " portable ", " external ", " datatraveler ", " jetflash ", " cruzer ", NULL
    };
    const char *const card_words[] = {" card reader ", " sd card ", " microsd ", " sdhc ", " sdxc ", " compactflash ", NULL};
    const char *const fixed_words[] = {" internal ", " embedded ", " emmc ", " non removable ", NULL};
    *portable = *fixed = *card = 0;
    for (int i = 0; portable_words[i]; ++i)
        if (strstr(description, portable_words[i])) *portable = 1;
    for (int i = 0; fixed_words[i]; ++i)
        if (strstr(description, fixed_words[i])) *fixed = 1;
    for (int i = 0; card_words[i]; ++i)
        if (strstr(description, card_words[i])) *card = 1;
}

/* Physical location and removable media are distinct. A fixed USB reader can
 * contain a removable card; a USB SSD usually reports fixed media. Hardware
 * evidence wins over descriptive hints. Scores express relative evidence,
 * with an uncertainty band when weaker signals disagree or are absent.
 * These labels are advisory; write authorization has its own safety checks. */
static void classify_device(device_t *dev) {
    unsigned evidence = dev->removal_evidence;
    if (evidence & REMOVAL_VIRTUAL_TRANSPORT) {
        set_removability(dev, DEVICE_REMOVABILITY_UNKNOWN, "Virtual or network-backed storage");
        return;
    }
    if (evidence & (REMOVAL_MEDIA_FLAG | REMOVAL_SD_MEDIA)) {
        set_removability(dev, DEVICE_REMOVABLE, evidence & REMOVAL_SD_MEDIA ?
                         "SD card media" : "Hardware reports removable media");
        return;
    }
    if ((evidence & (REMOVAL_EXTERNAL_LOCATION | REMOVAL_FIXED_LOCATION)) == (REMOVAL_EXTERNAL_LOCATION | REMOVAL_FIXED_LOCATION)) {
        set_removability(dev, DEVICE_REMOVABILITY_UNKNOWN, "Conflicting physical location information");
        return;
    }
    if (evidence & REMOVAL_EXTERNAL_LOCATION) {
        set_removability(dev, DEVICE_REMOVABLE, "Hardware reports an external or removable connection");
        return;
    }
    int portable_model, fixed_model, card_model;
    device_model_hints(dev, &portable_model, &fixed_model, &card_model);
    /* Card-reader metadata describes the media even if the reader is built in. */
    if ((evidence & REMOVAL_FIXED_LOCATION) && !(evidence & REMOVAL_CARD_READER_HINT) && !card_model) {
        set_removability(dev, DEVICE_FIXED, "Hardware reports a built-in connection");
        return;
    }

    int removable_score = 3 * (portable_model || card_model);
    int fixed_score = 3 * fixed_model;
    if (evidence & REMOVAL_EXTERNAL_TRANSPORT) removable_score += 6;
    else if (evidence & REMOVAL_BRIDGED_TRANSPORT) removable_score += 3;
    else if (evidence & REMOVAL_FIXED_TRANSPORT) fixed_score += 5;
    if (evidence & (REMOVAL_CARD_READER_HINT | REMOVAL_PORTABLE_DEVICE_HINT)) removable_score += 4;
    if (evidence & REMOVAL_MMC_MEDIA) fixed_score += 6;

    if (removable_score >= 3 && removable_score - fixed_score >= 3) {
        const char *reason = evidence & REMOVAL_CARD_READER_HINT ? "Card-reader metadata" :
                             card_model ? "Removable-card model" :
                             evidence & REMOVAL_EXTERNAL_TRANSPORT ? "External-capable transport" :
                             evidence & REMOVAL_BRIDGED_TRANSPORT ? "Bridged storage transport" :
                             evidence & REMOVAL_PORTABLE_DEVICE_HINT ? "Portable-drive metadata" : "Portable-drive model";
        set_removability(dev, DEVICE_LIKELY_REMOVABLE, reason);
    } else if (fixed_score >= 3 && fixed_score - removable_score >= 3) {
        const char *reason = evidence & REMOVAL_MMC_MEDIA ? "MMC media (typically embedded)" :
                             evidence & REMOVAL_FIXED_TRANSPORT ? "Typically internal transport" : "Fixed-drive model";
        set_removability(dev, DEVICE_LIKELY_FIXED, reason);
    } else {
        set_removability(dev, DEVICE_REMOVABILITY_UNKNOWN, removable_score || fixed_score ?
                         "Conflicting or weak removal signals" : "Insufficient device metadata");
    }
}

/* Match driver instances such as umass-sim0 without confusing da1 and da10. */
static int numbered_driver(const char *name, const char *driver) {
    size_t len = strlen(driver);
    return !strncmp(name, driver, len) && isdigit((unsigned char)name[len]) &&
           !name[len + strspn(name + len, "0123456789")];
}

static unsigned UI_UNUSED bsd_transport_evidence(const char *driver) {
    const char *const external[] = {"umass-sim", "umass", "uas", "usb", "uhub", "sbp", "sbp_targ", "firewire", NULL};
    const char *const fixed[] = {"ahcich", "ahci", "ata", "atabus", "ad", "ada", "wd", "nvme", "nvd", "nda", NULL};
    const char *const virtual[] = {"virtio", "vtblk", "vtscsi", "vd", "xbd", "vnd", "md", "cgd", "raid", NULL};
    for (int i = 0; external[i]; ++i) if (numbered_driver(driver, external[i])) return REMOVAL_EXTERNAL_TRANSPORT;
    for (int i = 0; fixed[i]; ++i) if (numbered_driver(driver, fixed[i])) return REMOVAL_FIXED_TRANSPORT;
    for (int i = 0; virtual[i]; ++i) if (numbered_driver(driver, virtual[i])) return REMOVAL_VIRTUAL_TRANSPORT;
    return 0;
}

static void UI_UNUSED bsd_card_evidence(device_t *dev) {
    /* The MMC disk drivers prefix their hardware-generated description with
     * the card family (SD, SDHC, MMC or MMCHC). */
    if (!numbered_driver(dev->name, "mmcsd") && !numbered_driver(dev->name, "sdda")) return;
    if (!strncmp(dev->model, "SD ", 3) || !strncmp(dev->model, "SDHC ", 5))
        dev->removal_evidence |= REMOVAL_SD_MEDIA;
    else if (!strncmp(dev->model, "MMC ", 4) || !strncmp(dev->model, "MMCHC ", 6))
        dev->removal_evidence |= REMOVAL_MMC_MEDIA;
}

static void UI_UNUSED note_device_transport(device_t *dev, unsigned evidence, const char *bus) {
    if (!evidence) return;
    if (!dev->bus[0] || ((evidence & REMOVAL_EXTERNAL_TRANSPORT) &&
                        !(dev->removal_evidence & REMOVAL_EXTERNAL_TRANSPORT)))
        snprintf(dev->bus, sizeof(dev->bus), "%s", bus);
    dev->removal_evidence |= evidence;
}

int is_device_readonly(const char *path) {
#if defined(__linux__)
    char block_name[128];
    if (linux_block_name_from_path(path, block_name, sizeof(block_name)) == 0) {
        char ro_path[512];
        snprintf(ro_path, sizeof(ro_path), "/sys/block/%s/ro", block_name);
        uint64_t ro = read_u64_file(ro_path);
        if (ro != 0) return 1;
    }
#endif
#if defined(__APPLE__)
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd >= 0) {
        uint32_t writable = 0;
        int result = ioctl(fd, DKIOCISWRITABLE, &writable);
        close(fd);
        if (result == 0) return writable == 0;
    }
#endif
#ifdef BLKROGET
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        int ro = 0;
        if (ioctl(fd, BLKROGET, &ro) == 0) { close(fd); return ro != 0; }
        close(fd);
    }
#endif
    /* Permission denial is not the same thing as hardware/media read-only. */
    (void)path;
    return 0;
}

#if defined(__linux__)
static int linux_read_attribute(const char *directory, const char *attribute, char *value, size_t len) {
    char path[PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/%s", directory, attribute) >= (int)sizeof(path)) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int ok = fgets(value, (int)len, f) != NULL;
    fclose(f);
    if (!ok) return -1;
    size_t n = strlen(value);
    if (n == len - 1 && value[n - 1] != '\n') return -1;
    while (n && isspace((unsigned char)value[n - 1])) value[--n] = '\0';
    return 0;
}

static int linux_subsystem(const char *directory, char *name, size_t len) {
    char path[PATH_MAX], link[PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/subsystem", directory) >= (int)sizeof(path)) return -1;
    ssize_t n = readlink(path, link, sizeof(link) - 1);
    if (n <= 0 || (size_t)n == sizeof(link) - 1) return -1;
    link[n] = '\0';
    const char *base = strrchr(link, '/');
    base = base ? base + 1 : link;
    size_t size = strlen(base);
    if (size >= len) return -1;
    memcpy(name, base, size + 1);
    return 0;
}

/* Optional udev properties fill in gaps on systems where the live transport
 * is unavailable. A udev database is not required, and its bus hints never
 * override the live kernel's bus information. */
static void linux_udev_evidence(const char *block, const char *udev_dir, device_t *dev) {
    char number[64], path[PATH_MAX], bus[64] = "";
    unsigned major_number, minor_number;
    char extra;
    if (linux_read_attribute(block, "dev", number, sizeof(number)) ||
        sscanf(number, "%u:%u%c", &major_number, &minor_number, &extra) != 2 ||
        snprintf(path, sizeof(path), "%s/b%u:%u", udev_dir, major_number, minor_number) >= (int)sizeof(path))
        return;
    FILE *f = fopen(path, "r");
    if (!f) return;
    unsigned evidence = 0;
    const char *path_bus = NULL;
    char *line = NULL;
    size_t capacity = 0;
    while (getline(&line, &capacity, f) >= 0) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(line, "E:ID_BUS=", 9)) snprintf(bus, sizeof(bus), "%s", line + 9);
        else if (!strncmp(line, "E:ID_PATH=", 10)) {
            const char *value = line + 10;
            if (strstr(value, "-usb-") || strstr(value, "-usbv2-") || strstr(value, "-usbv3-"))
                path_bus = "USB";
            else if (strstr(value, "-ieee1394-")) path_bus = "FireWire";
            else if (strstr(value, "-thunderbolt-")) path_bus = "Thunderbolt";
        } else if (!strcmp(line, "E:ID_DRIVE_THUMB=1")) evidence |= REMOVAL_PORTABLE_DEVICE_HINT;
        else if (!strcmp(line, "E:ID_DRIVE_FLASH_SD=1") || !strcmp(line, "E:ID_DRIVE_FLASH_CF=1") ||
                 !strcmp(line, "E:ID_DRIVE_FLASH_MS=1") || !strcmp(line, "E:ID_DRIVE_FLASH_SM=1"))
            evidence |= REMOVAL_CARD_READER_HINT;
    }
    int ok = !ferror(f);
    free(line);
    fclose(f);
    if (!ok) return;

    if (!(dev->removal_evidence & (REMOVAL_MMC_MEDIA | REMOVAL_VIRTUAL_TRANSPORT)))
        dev->removal_evidence |= evidence;
    if (dev->removal_evidence & (REMOVAL_EXTERNAL_TRANSPORT | REMOVAL_FIXED_TRANSPORT |
                                 REMOVAL_VIRTUAL_TRANSPORT | REMOVAL_SD_MEDIA | REMOVAL_MMC_MEDIA)) return;
    if (path_bus) note_device_transport(dev, REMOVAL_EXTERNAL_TRANSPORT, path_bus);
    else if (!strcmp(bus, "usb") || !strcmp(bus, "firewire") ||
        !strcmp(bus, "thunderbolt") || !strcmp(bus, "esata"))
        note_device_transport(dev, REMOVAL_EXTERNAL_TRANSPORT, bus);
    else if (!strcmp(bus, "ata") || !strcmp(bus, "sata") || !strcmp(bus, "nvme") || !strcmp(bus, "sas"))
        note_device_transport(dev, REMOVAL_FIXED_TRANSPORT, bus);
    else if (!strcmp(bus, "virtio") || !strcmp(bus, "iscsi"))
        note_device_transport(dev, REMOVAL_VIRTUAL_TRANSPORT, bus);
}

/* Walk actual device ancestors so a USB-to-SATA/NVMe bridge is still detected
 * as USB, and the fixed PCI controller beneath a USB port is not mistaken for
 * the location of its attached storage. The numeric block removable flag only
 * describes the medium, while the USB/PCI removable strings describe location. */
static void linux_removal_evidence(const char *sysfs, const char *udev_dir, device_t *dev) {
    char block[PATH_MAX], node[PATH_MAX], devices[PATH_MAX], value[128];
    if (snprintf(block, sizeof(block), "%s/block/%s", sysfs, dev->name) >= (int)sizeof(block) ||
        snprintf(devices, sizeof(devices), "%s/devices/", sysfs) >= (int)sizeof(devices)) return;
    if (linux_read_attribute(block, "removable", value, sizeof(value)) == 0 && !strcmp(value, "1"))
        dev->removal_evidence |= REMOVAL_MEDIA_FLAG;

    int usb_endpoint_seen = 0, usb_fixed = 0, pci_endpoint_seen = 0, pci_fixed = 0, nvme = 0;
    size_t devices_len = strlen(devices);
    if (realpath(block, node) && !strncmp(node, devices, devices_len)) {
        if (!strncmp(node + devices_len, "virtual/", 8))
            note_device_transport(dev, REMOVAL_VIRTUAL_TRANSPORT, "Virtual");
        while (strlen(node) > devices_len) {
            char *slash = strrchr(node, '/');
            const char *name = slash + 1;
            char subsystem[64] = "";
            (void)linux_subsystem(node, subsystem, sizeof(subsystem));
            if (!strcmp(subsystem, "usb")) {
                note_device_transport(dev, REMOVAL_EXTERNAL_TRANSPORT, "USB");
                /* Only physical USB devices have meaningful port location. */
                if (!numbered_driver(name, "usb") && !strchr(name, ':')) {
                    if (linux_read_attribute(node, "removable", value, sizeof(value)) == 0) {
                        if (!strcmp(value, "removable")) dev->removal_evidence |= REMOVAL_EXTERNAL_LOCATION;
                        if (!usb_endpoint_seen && !strcmp(value, "fixed")) usb_fixed = 1;
                    }
                    usb_endpoint_seen = 1;
                }
            } else if (!strcmp(subsystem, "pci")) {
                if (linux_read_attribute(node, "removable", value, sizeof(value)) == 0) {
                    if (!strcmp(value, "removable")) dev->removal_evidence |= REMOVAL_EXTERNAL_LOCATION;
                    if (!pci_endpoint_seen && !strcmp(value, "fixed")) pci_fixed = 1;
                }
                pci_endpoint_seen = 1;
            } else if (!strcmp(subsystem, "firewire") || !strcmp(subsystem, "thunderbolt")) {
                note_device_transport(dev, REMOVAL_EXTERNAL_TRANSPORT,
                                      !strcmp(subsystem, "firewire") ? "FireWire" : "Thunderbolt");
            } else if (!strcmp(subsystem, "mmc")) {
                if (linux_read_attribute(node, "type", value, sizeof(value)) == 0) {
                    if (!strcmp(value, "SD") || !strcmp(value, "SDcombo"))
                        note_device_transport(dev, REMOVAL_SD_MEDIA, "SD");
                    else if (!strcmp(value, "MMC"))
                        note_device_transport(dev, REMOVAL_MMC_MEDIA, "MMC");
                }
            } else if (!strcmp(subsystem, "nvme")) {
                nvme = 1;
                note_device_transport(dev, REMOVAL_FIXED_TRANSPORT, "NVMe");
            } else if (!strcmp(subsystem, "ata") || numbered_driver(name, "ata") ||
                       !strcmp(subsystem, "sas_device")) {
                note_device_transport(dev, REMOVAL_FIXED_TRANSPORT,
                                      !strcmp(subsystem, "sas_device") ? "SAS" : "ATA");
            } else if (!strcmp(subsystem, "virtio") || !strcmp(subsystem, "xen") ||
                       !strcmp(subsystem, "vmbus") || !strcmp(subsystem, "iscsi_session")) {
                note_device_transport(dev, REMOVAL_VIRTUAL_TRANSPORT, subsystem);
            }
            *slash = '\0';
        }
        if (!(dev->removal_evidence & REMOVAL_EXTERNAL_LOCATION) &&
            (usb_fixed || (nvme && pci_fixed && !(dev->removal_evidence & REMOVAL_EXTERNAL_TRANSPORT))))
            dev->removal_evidence |= REMOVAL_FIXED_LOCATION;
    }
    linux_udev_evidence(block, udev_dir, dev);
}

void get_device_model_linux(const char *dev_name, char *model, size_t len) {
    char sysfs_path[512];
    char dev_path[160];
    char base_name[128];

    snprintf(dev_path, sizeof(dev_path), "/dev/%s", dev_name);
    if (linux_block_name_from_path(dev_path, base_name, sizeof(base_name)) != 0) return;
    
    snprintf(sysfs_path, sizeof(sysfs_path), 
             "/sys/block/%s/device/model", base_name);
    
    FILE *f = fopen(sysfs_path, "r");
    if (f) {
        if (fgets(model, (int)len, f)) {
            model[strcspn(model, "\n")] = '\0';
            size_t mlen = strlen(model);
            while (mlen > 0 && model[mlen - 1] == ' ') {
                model[--mlen] = '\0';
            }
        }
        fclose(f);
    }
}

void get_device_vendor_linux(const char *dev_name, char *vendor, size_t len) {
    char sysfs_path[512];
    char dev_path[160];
    char base_name[128];

    snprintf(dev_path, sizeof(dev_path), "/dev/%s", dev_name);
    if (linux_block_name_from_path(dev_path, base_name, sizeof(base_name)) != 0) return;
    
    snprintf(sysfs_path, sizeof(sysfs_path), 
             "/sys/block/%s/device/vendor", base_name);
    
    FILE *f = fopen(sysfs_path, "r");
    if (f) {
        if (fgets(vendor, (int)len, f)) {
            vendor[strcspn(vendor, "\n")] = '\0';
            size_t vlen = strlen(vendor);
            while (vlen > 0 && vendor[vlen - 1] == ' ') {
                vendor[--vlen] = '\0';
            }
        }
        fclose(f);
    }
}
#endif

int enumerate_devices_linux(device_t *devices, int max_devices) {
#if defined(__linux__)
    int count = 0;
    DIR *dir = opendir("/sys/block");
    
    if (!dir) return -1;
    
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && count < max_devices) {
        if (entry->d_name[0] == '.') continue;
        if (strncmp(entry->d_name, "loop", 4) == 0) continue;
        if (strncmp(entry->d_name, "ram", 3) == 0) continue;
        if (strncmp(entry->d_name, "dm-", 3) == 0) continue;
        if (strncmp(entry->d_name, "sr", 2) == 0) continue;
        if (strncmp(entry->d_name, "fd", 2) == 0) continue;
        if (strncmp(entry->d_name, "md", 2) == 0) continue;
        if (strncmp(entry->d_name, "nbd", 3) == 0) continue;
        if (strncmp(entry->d_name, "zram", 4) == 0) continue;
        
        device_t *dev = &devices[count];
        memset(dev, 0, sizeof(device_t));
        
        snprintf(dev->path, sizeof(dev->path), "/dev/%s", entry->d_name);
        snprintf(dev->name, sizeof(dev->name), "%s", entry->d_name);
        if (!valid_target_device_path(dev->path)) continue;
        
        dev->size = get_device_size(dev->path);
        if (dev->size == 0) continue;
        
        dev->sector_size = get_device_sector_size(dev->path);
        dev->readonly = is_device_readonly(dev->path);
        
        get_device_model_linux(entry->d_name, dev->model, sizeof(dev->model));
        get_device_vendor_linux(entry->d_name, dev->vendor, sizeof(dev->vendor));
        linux_removal_evidence("/sys", "/run/udev/data", dev);
        
        count++;
    }
    
    closedir(dir);
    return count;
#else
    (void)devices;
    (void)max_devices;
    return 0;
#endif
}

/* Return a whole-disk raw path for either macOS spelling. Partitions and
 * arbitrary character devices are never valid targets. */
static int UI_UNUSED macos_raw_path(const char *path, char *out, size_t len) {
    const char *number;
    if (!strncmp(path, "/dev/rdisk", 10)) number = path + 10;
    else if (!strncmp(path, "/dev/disk", 9)) number = path + 9;
    else return -1;
    if (!*number || number[strspn(number, "0123456789")]) return -1;
    int n = snprintf(out, len, "/dev/rdisk%s", number);
    return n > 0 && (size_t)n < len ? 0 : -1;
}

/* diskutil's C-locale text has one key/value per line. */
static int UI_UNUSED diskutil_field(const char *text, const char *key, char *out, size_t len) {
    size_t key_len = strlen(key);
    for (const char *line = text; *line;) {
        const char *end = strchr(line, '\n');
        if (!end) end = line + strlen(line);
        const char *value = line;
        while (value < end && (*value == ' ' || *value == '\t')) ++value;
        if ((size_t)(end - value) > key_len && !memcmp(value, key, key_len) &&
            value[key_len] == ':') {
            value += key_len + 1;
            while (value < end && (*value == ' ' || *value == '\t')) ++value;
            while (end > value && (end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t')) --end;
            size_t n = (size_t)(end - value);
            if (n >= len) return -1;
            memcpy(out, value, n);
            out[n] = '\0';
            return 0;
        }
        line = *end ? end + 1 : end;
    }
    return -1;
}

static int UI_UNUSED parse_macos_disk_info(const char *info, device_t *dev) {
    char value[512];
    if (diskutil_field(info, "Whole", value, sizeof(value)) != 0 || strcmp(value, "Yes") != 0 ||
        diskutil_field(info, "Device Location", value, sizeof(value)) != 0 || strcmp(value, "External") != 0)
        return -1;
    if (diskutil_field(info, "Virtual", value, sizeof(value)) == 0 && strcmp(value, "No") != 0)
        return -1;
    dev->removal_evidence |= REMOVAL_EXTERNAL_LOCATION;
    if (diskutil_field(info, "Disk Size", value, sizeof(value)) == 0 ||
        diskutil_field(info, "Total Size", value, sizeof(value)) == 0) {
        const char *bytes = strchr(value, '(');
        if (bytes) {
            char *end = NULL;
            errno = 0;
            unsigned long long result = strtoull(bytes + 1, &end, 10);
            if (!errno && end != bytes + 1 && !strncmp(end, " Bytes", 6))
                dev->size = (uint64_t)result;
        }
    }
    if (diskutil_field(info, "Device Block Size", value, sizeof(value)) == 0) {
        unsigned int sector;
        if (sscanf(value, "%u", &sector) == 1) dev->sector_size = sector;
    }
    if (diskutil_field(info, "Media Read-Only", value, sizeof(value)) == 0)
        dev->readonly = strcmp(value, "No") != 0;
    else dev->readonly = 1;
    if (diskutil_field(info, "Device / Media Name", value, sizeof(value)) == 0)
        snprintf(dev->model, sizeof(dev->model), "%s", value);
    if (diskutil_field(info, "Protocol", value, sizeof(value)) == 0)
        snprintf(dev->bus, sizeof(dev->bus), "%s", value);
    return 0;
}

static int UI_UNUSED parse_macos_external_heading(const char *line, char *path, size_t len) {
    if (strncmp(line, "/dev/disk", 9) != 0 || !strstr(line, "(external, physical)")) return -1;
    char node[64];
    if (sscanf(line, "%63s", node) != 1) return -1;
    return macos_raw_path(node, path, len);
}

int enumerate_devices_macos(device_t *devices, int max_devices) {
#if defined(__APPLE__)
    int count = 0;
    char *listing = malloc(256 * 1024);
    if (!listing) return -1;
    const char *args[] = {"diskutil", "list", NULL};
    if (run_cmdv_capture(args, listing, 256 * 1024) != 0) {
        free(listing);
        return -1;
    }
    char *save = NULL;
    for (char *line = strtok_r(listing, "\n", &save); line && count < max_devices;
         line = strtok_r(NULL, "\n", &save)) {
        device_t *dev = &devices[count];
        memset(dev, 0, sizeof(*dev));
        if (parse_macos_external_heading(line, dev->path, sizeof(dev->path)) != 0)
            continue;
        snprintf(dev->name, sizeof(dev->name), "%s", dev->path + 6);

        /* diskutil supplies geometry without requiring an unprivileged open of rdisk. */
        char info[32 * 1024];
        const char *info_args[] = {"diskutil", "info", dev->path, NULL};
        if (run_cmdv_capture(info_args, info, sizeof(info)) != 0 ||
            parse_macos_disk_info(info, dev) != 0) continue;
        if (!dev->size) dev->size = get_device_size(dev->path);
        if (!dev->sector_size) dev->sector_size = get_device_sector_size(dev->path);
        if (!dev->model[0]) snprintf(dev->model, sizeof(dev->model), "macOS disk %s", dev->name);
        if (dev->size && dev->sector_size) ++count;
    }
    free(listing);
    return count;
#else
    (void)devices;
    (void)max_devices;
    return 0;
#endif
}

/* CAM's verbose listing identifies the adapter for each SCSI bus. A da disk
 * can be attached to USB, SATA, a RAID controller or a virtual adapter. */
static void UI_UNUSED parse_cam_removal_evidence(char *listing, device_t *devices, int count) {
    int bus_number = -1;
    char adapter[64] = "", *save = NULL;
    for (char *line = strtok_r(listing, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        int number;
        char driver[64];
        if (sscanf(line, " scbus%d on %63s", &number, driver) == 2) {
            bus_number = number;
            snprintf(adapter, sizeof(adapter), "%s", driver);
            continue;
        }
        char *bus = strstr(line, " at scbus");
        char *peripherals = strrchr(line, '(');
        char *end = strrchr(line, ')');
        if (!bus || sscanf(bus, " at scbus%d", &number) != 1 || number != bus_number ||
            !peripherals || peripherals <= bus || !end || end <= peripherals) continue;
        *end = '\0';
        char *names = NULL;
        for (char *name = strtok_r(peripherals + 1, ", \t", &names); name;
             name = strtok_r(NULL, ", \t", &names)) {
            for (int i = 0; i < count; ++i) {
                device_t *dev = &devices[i];
                if (strcmp(name, dev->name)) continue;
                note_device_transport(dev, bsd_transport_evidence(adapter), adapter);
                char *model = strchr(line, '<');
                char *model_end = model ? strchr(model + 1, '>') : NULL;
                if (!dev->model[0] && model_end && model_end < bus)
                    snprintf(dev->model, sizeof(dev->model), "%.*s", (int)(model_end - model - 1), model + 1);
                bsd_card_evidence(dev);
                break;
            }
        }
    }
}

#if defined(__FreeBSD__) || defined(__DragonFly__)
static void bsd_cam_evidence(device_t *devices, int count) {
    if (!count || access("/dev/xpt0", R_OK | W_OK) != 0) return;
    char *listing = malloc(256 * 1024);
    if (!listing) return;
    const char *args[] = {"camcontrol", "devlist", "-v", NULL};
    if (run_cmdv_capture(args, listing, 256 * 1024) == 0)
        parse_cam_removal_evidence(listing, devices, count);
    free(listing);
}

static void bsd_disk_evidence(device_t *dev) {
    dev->removal_evidence |= bsd_transport_evidence(dev->name);
    bsd_card_evidence(dev);
    if (numbered_driver(dev->name, "da")) {
        char key[128], flags[512] = "";
        snprintf(key, sizeof(key), "kern.cam.da.%s.flags", dev->name + 2);
        size_t len = sizeof(flags) - 1;
        if (sysctlbyname(key, flags, &len, NULL, 0) == 0 && strstr(flags, "PACK_REMOVABLE"))
            dev->removal_evidence |= REMOVAL_MEDIA_FLAG;
    }
#if defined(__FreeBSD__) && defined(DIOCGATTR)
    int fd = open(dev->path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd >= 0) {
        struct diocgattr_arg attr = {0};
        snprintf(attr.name, sizeof(attr.name), "GEOM::attachment");
        attr.len = sizeof(attr.value.str);
        if (ioctl(fd, DIOCGATTR, &attr) == 0) {
            attr.value.str[sizeof(attr.value.str) - 1] = '\0';
            note_device_transport(dev, bsd_transport_evidence(attr.value.str), attr.value.str);
        }
        close(fd);
    }
#endif
}
#endif

/* NetBSD drvctl -lt reports the current tree with two spaces per depth. Match
 * the entire device name and inherit the transport of its actual ancestors. */
static void UI_UNUSED parse_netbsd_removal_evidence(char *tree, device_t *devices, int count) {
    unsigned ancestors[64] = {0};
    size_t previous_depth = 0;
    char *save = NULL;
    for (char *line = strtok_r(tree, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        size_t spaces = strspn(line, " "), depth = spaces / 2;
        const char *name = line + spaces;
        if (spaces % 2 || depth >= sizeof(ancestors) / sizeof(ancestors[0]) || depth > previous_depth + 1)
            continue;
        unsigned evidence = bsd_transport_evidence(name);
        if (depth) evidence |= ancestors[depth - 1];
        ancestors[depth] = evidence;
        previous_depth = depth;
        for (int i = 0; i < count; ++i) {
            if (!strcmp(devices[i].name, name)) devices[i].removal_evidence |= evidence;
        }
    }
}

#if defined(__OpenBSD__) || defined(__NetBSD__)
static void bsd_disklabel_evidence(device_t *dev) {
    dev->removal_evidence |= bsd_transport_evidence(dev->name);
    int fd = open(dev->path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return;
    struct disklabel label = {0};
#if defined(__NetBSD__)
    if (ioctl(fd, DIOCGDEFLABEL, &label) == 0) {
        if (label.d_flags & D_REMOVABLE) dev->removal_evidence |= REMOVAL_MEDIA_FLAG;
        snprintf(dev->model, sizeof(dev->model), "%.*s", (int)sizeof(label.d_typename), label.d_typename);
    }
#else
    if (ioctl(fd, DIOCGPDINFO, &label) == 0)
        snprintf(dev->model, sizeof(dev->model), "%.*s", (int)sizeof(label.d_packname), label.d_packname);
    if (numbered_driver(dev->name, "sd")) {
        struct scsi_addr address = {0};
        if (ioctl(fd, SCIOCIDENTIFY, &address) == 0) {
            if (address.type == TYPE_ATAPI) note_device_transport(dev, REMOVAL_BRIDGED_TRANSPORT, "USB/ATAPI");
            else if (address.type == TYPE_SCSI) note_device_transport(dev, REMOVAL_FIXED_TRANSPORT, "SCSI");
        }

        /* Standard read-only SCSI INQUIRY reports the removable-media bit,
         * vendor and model even when a drive has no native disklabel. */
        unsigned char inquiry[36] = {0};
        scsireq_t request = {0};
        request.flags = SCCMD_READ;
        request.timeout = 2000;
        request.cmdlen = 6;
        request.cmd[0] = 0x12; /* INQUIRY */
        request.cmd[4] = sizeof(inquiry);
        request.databuf = (char *)inquiry;
        request.datalen = sizeof(inquiry);
        request.senselen = sizeof(request.sense);
        if (ioctl(fd, SCIOCCOMMAND, &request) == 0 && request.retsts == SCCMD_OK && request.datalen_used >= 2) {
            if (inquiry[1] & 0x80) dev->removal_evidence |= REMOVAL_MEDIA_FLAG;
            if (request.datalen_used >= 32) {
                for (size_t i = 8; i < 32; ++i)
                    if (inquiry[i] < 32 || inquiry[i] > 126) inquiry[i] = ' ';
                snprintf(dev->vendor, sizeof(dev->vendor), "%.8s", (char *)inquiry + 8);
                snprintf(dev->model, sizeof(dev->model), "%.16s", (char *)inquiry + 16);
            }
        }
    }
#endif
    close(fd);
}
#endif

int enumerate_devices_freebsd(device_t *devices, int max_devices) {
#if defined(__FreeBSD__)
    char *listing = malloc(256 * 1024);
    if (!listing) return 0;
    const char *args[] = {"geom", "disk", "list", NULL};
    if (run_cmdv_capture(args, listing, 256 * 1024) != 0) { free(listing); return -1; }
    int count = 0;
    char *save = NULL;
    device_t *current = NULL;
    for (char *line = strtok_r(listing, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char name[128];
        if (sscanf(line, "Geom name: %127s", name) == 1) {
            if (count >= max_devices) break;
            current = &devices[count];
            memset(current, 0, sizeof(*current));
            snprintf(current->name, sizeof(current->name), "%s", name);
            snprintf(current->path, sizeof(current->path), "/dev/%s", name);
            current->size = get_device_size(current->path);
            current->sector_size = get_device_sector_size(current->path);
            current->readonly = is_device_readonly(current->path);
            count++;
        } else if (current && strstr(line, "Mediasize:")) {
            const char *value = strstr(line, "Mediasize:") + strlen("Mediasize:");
            while (*value == ' ' || *value == '\t') value++;
            char *end = NULL;
            errno = 0;
            unsigned long long media_size = strtoull(value, &end, 10);
            if (!errno && end != value && media_size > 0)
                current->size = (uint64_t)media_size;
        } else if (current && strstr(line, "Sectorsize:")) {
            unsigned sector_size = 0;
            if (sscanf(strstr(line, "Sectorsize:") + strlen("Sectorsize:"), "%u", &sector_size) == 1)
                current->sector_size = sector_size;
        } else if (current && strstr(line, "descr:")) {
            char *descr = strstr(line, "descr:") + 6;
            while (*descr == ' ') descr++;
            snprintf(current->model, sizeof(current->model), "%s", descr);
        } else if (current && diskutil_field(line, "attachment", name, sizeof(name)) == 0) {
            note_device_transport(current, bsd_transport_evidence(name), name);
        }
    }
    free(listing);
    int visible = 0;
    for (int i = 0; i < count; ++i) {
        if (!devices[i].size) continue;
        bsd_disk_evidence(&devices[i]);
        if (visible != i) devices[visible] = devices[i];
        ++visible;
    }
    bsd_cam_evidence(devices, visible);
    return visible;
#elif defined(__DragonFly__)
    /* DragonFly uses native disk slices, rather than FreeBSD's GEOM. */
    DIR *dir = opendir("/dev");
    if (!dir) return -1;
    const char *prefixes[] = {"da", "ad", "ada", "nvme", "nvd", "mmcsd", NULL};
    int count = 0;
    struct dirent *entry;
    while (count < max_devices && (entry = readdir(dir)) != NULL) {
        int whole = 0;
        for (int i = 0; prefixes[i]; ++i) {
            size_t prefix = strlen(prefixes[i]);
            if (strncmp(entry->d_name, prefixes[i], prefix)) continue;
            const char *unit = entry->d_name + prefix;
            if (*unit && !unit[strspn(unit, "0123456789")]) whole = 1;
        }
        if (!whole) continue;
        device_t *dev = &devices[count];
        memset(dev, 0, sizeof(*dev));
        snprintf(dev->path, sizeof(dev->path), "/dev/%s", entry->d_name);
        snprintf(dev->name, sizeof(dev->name), "%s", entry->d_name);
        dev->size = get_device_size(dev->path);
        dev->sector_size = get_device_sector_size(dev->path);
        dev->readonly = is_device_readonly(dev->path);
        if (dev->size && dev->sector_size) {
            bsd_disk_evidence(dev);
            ++count;
        }
    }
    closedir(dir);
    bsd_cam_evidence(devices, count);
    return count;
#else
    (void)devices; (void)max_devices;
    return 0;
#endif
}

int enumerate_devices_openbsd(device_t *devices, int max_devices) {
#if defined(__OpenBSD__)
    int count = 0;
    char line[4096];
    const char *args[] = {"sysctl", "-n", "hw.disknames", NULL};
    if (run_cmdv_capture(args, line, sizeof(line)) == 0) {
        char *token = strtok(line, ",");
        while (token && count < max_devices) {
            while (*token == ' ') token++;
            char *colon = strchr(token, ':');
            if (colon) *colon = '\0';
            
            token[strcspn(token, "\n")] = '\0';
            
            if (strlen(token) > 0 && strncmp(token, "cd", 2) != 0 && 
                strncmp(token, "fd", 2) != 0) {
                
                device_t *dev = &devices[count];
                memset(dev, 0, sizeof(device_t));
                
#ifdef RAW_PART
                snprintf(dev->path, sizeof(dev->path), "/dev/r%s%c", token, 'a' + RAW_PART);
#else
                snprintf(dev->path, sizeof(dev->path), "/dev/r%sc", token);
#endif
                strncpy(dev->name, token, sizeof(dev->name) - 1);
                
                dev->size = get_device_size(dev->path);
                if (dev->size > 0) {
                    dev->sector_size = get_device_sector_size(dev->path);
                    dev->readonly = is_device_readonly(dev->path);
                    bsd_disklabel_evidence(dev);
                    count++;
                }
            }
            
            token = strtok(NULL, ",");
        }
    }
    
    return count;
#else
    (void)devices;
    (void)max_devices;
    return 0;
#endif
}

int enumerate_devices_netbsd(device_t *devices, int max_devices) {
#if defined(__NetBSD__)
    int count = 0;
    int raw_partition = -1;
    size_t raw_size = sizeof(raw_partition);
    if (sysctlbyname("kern.rawpartition", &raw_partition, &raw_size, NULL, 0) != 0 ||
        raw_partition < 0 || raw_partition > 25) return -1;
    char line[4096];
    const char *args[] = {"sysctl", "-n", "hw.disknames", NULL};
    if (run_cmdv_capture(args, line, sizeof(line)) == 0) {
        char *token = strtok(line, " ");
        while (token && count < max_devices) {
            token[strcspn(token, "\n")] = '\0';
            
            if (strncmp(token, "cd", 2) != 0 && strncmp(token, "fd", 2) != 0 &&
                strncmp(token, "dk", 2) != 0 && *token) {
                device_t *dev = &devices[count];
                memset(dev, 0, sizeof(device_t));
                
                snprintf(dev->path, sizeof(dev->path), "/dev/r%s%c", token, 'a' + raw_partition);
                strncpy(dev->name, token, sizeof(dev->name) - 1);
                
                dev->size = get_device_size(dev->path);
                if (dev->size > 0) {
                    dev->sector_size = get_device_sector_size(dev->path);
                    dev->readonly = is_device_readonly(dev->path);
                    bsd_disklabel_evidence(dev);
                    count++;
                }
            }
            
            token = strtok(NULL, " ");
        }
    }
    if (count && access("/dev/drvctl", R_OK) == 0) {
        char *tree = malloc(256 * 1024);
        if (tree) {
            const char *tree_args[] = {"drvctl", "-lt", NULL};
            if (run_cmdv_capture(tree_args, tree, 256 * 1024) == 0)
                parse_netbsd_removal_evidence(tree, devices, count);
            free(tree);
        }
    }
    
    return count;
#else
    (void)devices;
    (void)max_devices;
    return 0;
#endif
}

int enumerate_devices_solaris(device_t *devices, int max_devices) {
#if defined(__sun)
    int count = 0;
    DIR *dir = opendir("/dev/rdsk");
    
    if (!dir) return 0;
    
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && count < max_devices) {
        if (!strstr(entry->d_name, "s2")) continue;
        
        device_t *dev = &devices[count];
        memset(dev, 0, sizeof(device_t));
        
        snprintf(dev->path, sizeof(dev->path), "/dev/rdsk/%s", entry->d_name);
        snprintf(dev->name, sizeof(dev->name), "%s", entry->d_name);
        
        dev->size = get_device_size(dev->path);
        if (dev->size > 0) {
            dev->sector_size = get_device_sector_size(dev->path);
            count++;
        }
    }
    
    closedir(dir);
    return count;
#else
    (void)devices;
    (void)max_devices;
    return 0;
#endif
}

int enumerate_devices_generic(device_t *devices, int max_devices) {
    /* Discovery is best-effort; writing on an unknown OS is fail-closed. */
    const char *patterns[] = {"/dev/sd?", "/dev/hd?", "/dev/da?", "/dev/ada?",
                              "/dev/wd?", "/dev/disk?", NULL};
    int count = 0;
    for (int i = 0; patterns[i] && count < max_devices; i++) {
        glob_t globbuf = {0};
        if (glob(patterns[i], 0, NULL, &globbuf) == 0) {
            for (size_t j = 0; j < globbuf.gl_pathc && count < max_devices; j++) {
                const char *path = globbuf.gl_pathv[j];
                if (!valid_target_device_path(path)) continue;
                device_t *dev = &devices[count];
                memset(dev, 0, sizeof(*dev));
                snprintf(dev->path, sizeof(dev->path), "%s", path);
                snprintf(dev->name, sizeof(dev->name), "%s", strrchr(path, '/') + 1);
                dev->size = get_device_size(path);
                if (dev->size > 0) { dev->sector_size = get_device_sector_size(path); count++; }
            }
        }
        globfree(&globbuf);
    }
    return count;
}

int enumerate_devices(device_t *devices, int max_devices) {
    int count;
    switch (app.os) {
        case OS_LINUX:
            count = enumerate_devices_linux(devices, max_devices); break;
        case OS_MACOS:
            count = enumerate_devices_macos(devices, max_devices); break;
        case OS_FREEBSD:
        case OS_DRAGONFLY:
        case OS_MIDNIGHTBSD:
        case OS_HARDENEDBSD:
        case OS_GHOSTBSD:
        case OS_TRUEOS:
            count = enumerate_devices_freebsd(devices, max_devices); break;
        case OS_OPENBSD:
            count = enumerate_devices_openbsd(devices, max_devices); break;
        case OS_NETBSD:
            count = enumerate_devices_netbsd(devices, max_devices); break;
        case OS_SOLARIS:
        case OS_ILLUMOS:
            count = enumerate_devices_solaris(devices, max_devices); break;
        default:
            count = enumerate_devices_generic(devices, max_devices); break;
    }
    if (count < 0) return count;
    int visible = 0;
    for (int i = 0; i < count; ++i) {
        device_t *dev = &devices[i];
        struct stat st;
        if (stat(dev->path, &st) != 0 ||
            !(S_ISBLK(st.st_mode) || S_ISCHR(st.st_mode))) continue;
        dev->node_inode = (uint64_t)st.st_ino;
        dev->node_rdev = (uint64_t)st.st_rdev;
#if defined(__linux__)
        char seq_path[512];
        snprintf(seq_path, sizeof(seq_path), "/sys/block/%s/diskseq", dev->name);
        dev->disk_sequence = read_u64_file(seq_path);
#endif
        classify_device(dev);
        if (visible != i) devices[visible] = *dev;
        ++visible;
    }
    return visible;
}

static void device_identity(const device_t *device, char *out, size_t len) {
    snprintf(out, len, "%" PRIu64 ":%" PRIu64 ":%" PRIu64 ":%" PRIu64,
             device->size, device->node_inode, device->node_rdev, device->disk_sequence);
}

static int same_device(const device_t *a, const device_t *b) {
    return !strcmp(a->path, b->path) && a->size == b->size &&
           a->node_inode == b->node_inode && a->node_rdev == b->node_rdev &&
           a->disk_sequence == b->disk_sequence;
}

static int disk_writes_supported(void) {
#if defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__) || \
    defined(__DragonFly__) || defined(__OpenBSD__) || defined(__NetBSD__)
    return 1;
#else
    return 0;
#endif
}

static int windows_mode_supported(void) {
    return disk_writes_supported();
}

/* For non-Linux systems, require a successful whole-disk unmount and verify
 * with the OS mount table that no volume on this disk is still mounted.
 * Solaris/AIX/etc. need separate vetted mount/swap backends: fail closed. */
#if defined(__NetBSD__)
typedef struct statvfs ui_mount_stat_t;
#define UI_MOUNT_NOWAIT ST_NOWAIT
#else
/* This type is only used on BSD/macOS inside platform-specific blocks. */
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__DragonFly__) || defined(__OpenBSD__)
typedef struct statfs ui_mount_stat_t;
#define UI_MOUNT_NOWAIT MNT_NOWAIT
#endif
#endif

static int UI_UNUSED source_matches_whole_disk(const char *device, const char *source) {
#if defined(__APPLE__)
    char normalized[MAX_PATH_LEN];
    char normalized_source[MAX_PATH_LEN];
    if (!strncmp(device, "/dev/rdisk", 10)) {
        snprintf(normalized, sizeof(normalized), "/dev/disk%s", device + 10);
        device = normalized;
    }
    if (!strncmp(source, "/dev/rdisk", 10)) {
        snprintf(normalized_source, sizeof(normalized_source), "/dev/disk%s", source + 10);
        source = normalized_source;
    }
#elif defined(__OpenBSD__) || defined(__NetBSD__)
    char normalized[MAX_PATH_LEN];
    if (!strncmp(device, "/dev/r", 6) && strlen(device) > 7) {
        snprintf(normalized, sizeof(normalized), "/dev/%s", device + 6);
        size_t length = strlen(normalized);
        if (length > 1 && normalized[length - 1] >= 'a' && normalized[length - 1] <= 'z')
            normalized[length - 1] = '\0';
        size_t prefix = strlen(normalized);
        if (!strncmp(source, normalized, prefix) &&
            source[prefix] >= 'a' && source[prefix] <= 'p' && source[prefix+1] == '\0') return 1;
    }
#endif
#if defined(__FreeBSD__) || defined(__DragonFly__)
    size_t prefix = strlen(device);
    if (prefix && !strncmp(device, source, prefix) && isdigit((unsigned char)device[prefix - 1]) &&
        source[prefix] >= 'a' && source[prefix] <= 'p' && source[prefix + 1] == '\0') return 1;
#endif
    return !strcmp(device, source) || is_child_partition_path(device, source);
}

static int UI_UNUSED critical_mount_point(const char *path) {
    return !strcmp(path, "/") || !strcmp(path, "/usr") || !strcmp(path, "/var") ||
           !strcmp(path, "/boot") || !strcmp(path, "/boot/efi") || !strcmp(path, "/home") ||
           !strcmp(path, "/System/Volumes/Data") || !strcmp(path, "/System/Volumes/VM");
}

static int UI_UNUSED macos_source_whole(const char *source, char *out, size_t len) {
    if (!strncmp(source, "/dev/", 5)) source += 5;
    if (!strncmp(source, "rdisk", 5)) ++source;
    if (strncmp(source, "disk", 4)) return -1;
    size_t digits = strspn(source + 4, "0123456789");
    if (!digits) return -1;
    int n = snprintf(out, len, "/dev/rdisk%.*s", (int)digits, source + 4);
    return n > 0 && (size_t)n < len ? 0 : -1;
}

/* APFS volumes and snapshots live on synthesized disks. Find their physical
 * stores in diskutil's listing, including containers using more than one disk. */
static int UI_UNUSED macos_mount_relationship(const char *listing, const char *target,
                                               const char *source) {
    char source_whole[64], target_whole[64];
    if (macos_source_whole(source, source_whole, sizeof(source_whole)) != 0 ||
        macos_source_whole(target, target_whole, sizeof(target_whole)) != 0) return -1;
    if (!strcmp(source_whole, target_whole)) return 1;
    int in_container = 0, stores = 0;
    for (const char *p = listing; *p;) {
        const char *end = strchr(p, '\n');
        if (!end) end = p + strlen(p);
        char line[1024];
        size_t n = (size_t)(end - p);
        if (n >= sizeof(line)) return -1;
        memcpy(line, p, n); line[n] = '\0';
        p = *end ? end + 1 : end;
        if (!strncmp(line, "/dev/disk", 9)) {
            if (in_container) break;
            char whole[64];
            if (macos_source_whole(line, whole, sizeof(whole)) != 0 ||
                strcmp(whole, source_whole)) continue;
            if (strstr(line, "physical)") || strstr(line, "disk image)")) return 0;
            in_container = 1;
        } else if (in_container) {
            const char *store = strstr(line, "Physical Store");
            if (!store) continue;
            while ((store = strstr(store, "disk")) != NULL) {
                char whole[64];
                if (macos_source_whole(store, whole, sizeof(whole)) == 0) {
                    ++stores;
                    if (!strcmp(whole, target_whole)) return 1;
                }
                store += 4;
            }
        }
    }
    return in_container && stores ? 0 : -1;
}

#if defined(__FreeBSD__) || defined(__DragonFly__) || defined(__OpenBSD__) || defined(__NetBSD__)
/* Match GEOM provider names beneath a physical disk, including GPT labels
 * and encryption providers that do not share the disk's /dev name. */
static int UI_UNUSED geom_mount_relationship(const char *listing, const char *target,
                                              const char *source) {
    if (!strncmp(target, "/dev/", 5)) target += 5;
    if (!strncmp(source, "/dev/", 5)) source += 5;
    int under_target = 0, found = 0;
    for (const char *line = listing; *line;) {
        const char *end = strchr(line, '\n');
        if (!end) end = line + strlen(line);
        int level;
        char kind[64], provider[MAX_PATH_LEN];
        if (sscanf(line, "%d %63s %4095s", &level, kind, provider) == 3) {
            if (level == 0) under_target = !strcmp(kind, "DISK") && !strcmp(provider, target);
            if (!strcmp(provider, source)) {
                if (under_target) return 1;
                found = 1;
            }
        }
        line = *end ? end + 1 : end;
    }
    return found ? 0 : -1;
}

static int bsd_mount_relationship(const char *device, const char *source) {
    if (source_matches_whole_disk(device, source)) return 1;
    if (strncmp(source, "/dev/", 5) != 0) return -1;
    char resolved[MAX_PATH_LEN];
    if (realpath(source, resolved) && strcmp(source, resolved)) {
        if (source_matches_whole_disk(device, resolved)) return 1;
        source = resolved;
    }
#if defined(__FreeBSD__)
    char *graph = malloc(1024 * 1024);
    if (!graph) return -1;
    const char *args[] = {"sysctl", "-n", "kern.geom.conftxt", NULL};
    int result = run_cmdv_capture(args, graph, 1024 * 1024) == 0 ?
                 geom_mount_relationship(graph, device, source) : -1;
    free(graph);
    return result;
#else
#if defined(__NetBSD__)
    if (!strncmp(source, "/dev/dk", 7) || !strncmp(source, "/dev/rdk", 8)) {
        char raw[MAX_PATH_LEN];
        if (!strncmp(source, "/dev/dk", 7)) snprintf(raw, sizeof(raw), "/dev/r%s", source + 5);
        else snprintf(raw, sizeof(raw), "%s", source);
        int fd = open(raw, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        struct dkwedge_info wedge = {0};
        int rc = fd >= 0 ? ioctl(fd, DIOCGWEDGEINFO, &wedge) : -1;
        if (fd >= 0) close(fd);
        if (rc != 0) return -1;
        char parent[MAX_PATH_LEN];
        snprintf(parent, sizeof(parent), "/dev/%sa", wedge.dkw_parent);
        if (source_matches_whole_disk(device, parent)) return 1;
        /* Virtual wedge parents require an OS-specific mapper. */
        if (!strncmp(wedge.dkw_parent, "raid", 4) || !strncmp(wedge.dkw_parent, "cgd", 3))
            return -1;
        return 0;
    }
#endif
    const char *name = source + 5;
    if (*name == 'r') ++name;
    const char *prefixes[] = {"da", "ada", "ad", "sd", "wd", "ld", "nvme", "nvd", "mmcsd", "cd", NULL};
    for (int i = 0; prefixes[i]; ++i) {
        size_t n = strlen(prefixes[i]);
        if (!strncmp(name, prefixes[i], n) && isdigit((unsigned char)name[n])) return 0;
    }
    return -1;
#endif
}

static int bsd_active_zpool_unsafe(const char *device) {
#if defined(__FreeBSD__) || defined(__NetBSD__)
    char *listing = malloc(256 * 1024);
    if (!listing) return 1;
    const char *args[] = {"zpool", "status", "-P", NULL};
    int unsafe = run_cmdv_capture(args, listing, 256 * 1024) != 0;
    int found = 0;
    char *save = NULL;
    for (char *line = strtok_r(listing, "\n", &save); line && !unsafe;
         line = strtok_r(NULL, "\n", &save)) {
        char path[MAX_PATH_LEN];
        if (sscanf(line, "%4095s", path) != 1 || strncmp(path, "/dev/", 5)) continue;
        found = 1;
        if (bsd_mount_relationship(device, path) != 0) unsafe = 1;
    }
    free(listing);
    return unsafe || !found;
#else
    (void)device;
    return 1;
#endif
}

static int bsd_swap_path_unsafe(const char *device, const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 1;
    if (S_ISBLK(st.st_mode) || S_ISCHR(st.st_mode)) return bsd_mount_relationship(device, path) != 0;
    if (!S_ISREG(st.st_mode)) return 1;
    ui_mount_stat_t fs;
#if defined(__NetBSD__)
    if (statvfs(path, &fs) != 0) return 1;
#else
    if (statfs(path, &fs) != 0) return 1;
#endif
    if (!strcmp(fs.f_fstypename, "zfs")) return bsd_active_zpool_unsafe(device);
    return bsd_mount_relationship(device, fs.f_mntfromname) != 0;
}

static int bsd_target_has_swap(const char *device) {
#if defined(__OpenBSD__) || defined(__NetBSD__)
    int count = swapctl(SWAP_NSWAP, NULL, 0);
    if (count <= 0) return count < 0;
    struct swapent *entries = calloc((size_t)count, sizeof(*entries));
    if (!entries) return 1;
    int found = swapctl(SWAP_STATS, entries, count);
    int unsafe = found < 0 || found > count;
    for (int i = 0; !unsafe && i < found; ++i)
        unsafe = bsd_swap_path_unsafe(device, entries[i].se_path);
    free(entries);
    return unsafe;
#else
    char listing[32 * 1024];
    const char *args[] = {"swapinfo", "-k", NULL};
    if (run_cmdv_capture(args, listing, sizeof(listing)) != 0) return 1;
    char *save = NULL;
    for (char *line = strtok_r(listing, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char path[MAX_PATH_LEN];
        if (sscanf(line, "%4095s", path) == 1 && path[0] == '/' &&
            bsd_swap_path_unsafe(device, path)) return 1;
    }
    return 0;
#endif
}
#endif

static int UI_UNUSED target_has_critical_mount_portable(const char *device) {
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__DragonFly__) || \
    defined(__OpenBSD__) || defined(__NetBSD__)
    ui_mount_stat_t *mounts = NULL;
    int count = getmntinfo(&mounts, UI_MOUNT_NOWAIT);
    if (count <= 0 || !mounts) return 1;
#if defined(__APPLE__)
    char *listing = malloc(256 * 1024);
    if (!listing) return 1;
    const char *args[] = {"diskutil", "list", NULL};
    if (run_cmdv_capture(args, listing, 256 * 1024) != 0) { free(listing); return 1; }
    int unsafe = 0;
    for (int i = 0; i < count; ++i) {
        if (!critical_mount_point(mounts[i].f_mntonname)) continue;
        if (macos_mount_relationship(listing, device, mounts[i].f_mntfromname) != 0) {
            unsafe = 1; break;
        }
    }
    free(listing);
    return unsafe;
#else
    int pools_checked = 0;
    for (int i = 0; i < count; i++) {
        const char *source = mounts[i].f_mntfromname;
        if (!strcmp(mounts[i].f_fstypename, "zfs")) {
            if (!pools_checked && bsd_active_zpool_unsafe(device)) return 1;
            pools_checked = 1;
            continue;
        }
        if (critical_mount_point(mounts[i].f_mntonname) &&
            bsd_mount_relationship(device, source) != 0) return 1;
    }
    return bsd_target_has_swap(device);
#endif
#else
    (void)device;
    return 1;
#endif
}

static int UI_UNUSED unmount_device(const char *device) {
    if (!device || !*device) return -1;
#if defined(__APPLE__)
    char disk_path[MAX_PATH_LEN];
    if (!strncmp(device, "/dev/rdisk", 10))
        snprintf(disk_path, sizeof(disk_path), "/dev/disk%s", device + 10);
    else snprintf(disk_path, sizeof(disk_path), "%s", device);
    const char *args[] = {"diskutil", "unmountDisk", disk_path, NULL};
    if (run_program_quiet(args) != 0) return -1;
#elif defined(__FreeBSD__) || defined(__DragonFly__) || defined(__OpenBSD__) || defined(__NetBSD__)
    ui_mount_stat_t *mounts = NULL;
    int count = getmntinfo(&mounts, UI_MOUNT_NOWAIT);
    if (count <= 0 || !mounts) return -1;
    /* Unmount deepest mount points first, retrying until none remain. */
    for (int pass = 0; pass < count; ++pass) {
        int best = -1;
        size_t len = 0;
        for (int i = 0; i < count; i++) {
            if (!mounts[i].f_mntonname[0]) continue;
            int relationship = bsd_mount_relationship(device, mounts[i].f_mntfromname);
            if (relationship < 0 && !strncmp(mounts[i].f_mntfromname, "/dev/", 5)) return -1;
            if (relationship != 1) continue;
            if (critical_mount_point(mounts[i].f_mntonname)) return -1;
            size_t sz = strlen(mounts[i].f_mntonname);
            if (sz > len) { len = sz; best = i; }
        }
        if (best < 0) break;
        const char *args[] = {"umount", mounts[best].f_mntonname, NULL};
        if (run_program_quiet(args) != 0) return -1;
        mounts[best].f_mntonname[0] = 0;
    }
#else
    (void)device;
    errno = ENOTSUP;
    return -1;
#endif
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__DragonFly__) || \
    defined(__OpenBSD__) || defined(__NetBSD__)
    ui_mount_stat_t *after = NULL;
    int number = getmntinfo(&after, UI_MOUNT_NOWAIT);
    if (number <= 0 || !after) return -1;
    for (int i = 0; i < number; ++i) {
#if defined(__APPLE__)
        if (source_matches_whole_disk(device, after[i].f_mntfromname)) return -1;
#else
        if (bsd_mount_relationship(device, after[i].f_mntfromname) == 1) return -1;
#endif
    }
    return 0;
#endif
}

/* Coalesce partial reads (especially from decompressor pipes) into aligned
 * chunks. Nonblocking pipes let cancellation interrupt a stalled reader. */
static ssize_t read_chunk_full(int fd, unsigned char *buffer, size_t requested,
                               size_t io_limit, write_context_t *ctx, const atomic_int *stop) {
    size_t got = 0;
    while (got < requested) {
        if (write_cancelled(ctx) || (stop && atomic_load(stop))) {
            errno = ECANCELED;
            return -1;
        }
        size_t amount = requested - got;
        if (amount > io_limit) amount = io_limit;
        ssize_t n = read(fd, buffer + got, amount);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd ready = {fd, POLLIN, 0};
            int rc = poll(&ready, 1, 100);
            if (rc < 0 && errno != EINTR) return -1;
            continue;
        }
        if (n < 0) return -1;
        if (n == 0) break;
        got += (size_t)n;
    }
    return (ssize_t)got;
}

static size_t round_up_sector(size_t value, size_t sector) {
    if (!sector || value > SIZE_MAX - (sector - 1)) return 0;
    return ((value + sector - 1) / sector) * sector;
}

/* A bounded two-buffer reader overlaps image I/O/decompression with USB I/O.
 * If an extra buffer or thread is unavailable, the same API reads synchronously. */
typedef struct {
    int fd;
    size_t block_size;
    write_context_t *ctx;
    unsigned char *buffers[2];
    ssize_t lengths[2];
    int errors[2];
    unsigned head, tail, ready;
    int finished;
    int active;
    atomic_int stop;
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t changed;
} read_ahead_t;

static void *read_ahead_worker(void *arg) {
    read_ahead_t *reader = arg;
    for (;;) {
        pthread_mutex_lock(&reader->mutex);
        while (reader->ready == 2 && !reader->stop)
            pthread_cond_wait(&reader->changed, &reader->mutex);
        if (reader->stop) { pthread_mutex_unlock(&reader->mutex); break; }
        unsigned slot = reader->tail;
        pthread_mutex_unlock(&reader->mutex);

        ssize_t n = read_chunk_full(reader->fd, reader->buffers[slot],
                                    reader->block_size, reader->block_size, reader->ctx, &reader->stop);
        int error = n < 0 ? errno : 0;
        int finished = n < 0 || (size_t)n < reader->block_size;
        pthread_mutex_lock(&reader->mutex);
        reader->lengths[slot] = n;
        reader->errors[slot] = error;
        reader->tail = (slot + 1) % 2;
        ++reader->ready;
        reader->finished = finished;
        pthread_cond_broadcast(&reader->changed);
        pthread_mutex_unlock(&reader->mutex);
        if (finished) break;
    }
    return NULL;
}

static void read_ahead_start(read_ahead_t *reader, int fd, unsigned char *primary,
                             size_t block_size, size_t alignment, write_context_t *ctx) {
    memset(reader, 0, sizeof(*reader));
    atomic_init(&reader->stop, 0);
    reader->fd = fd;
    reader->block_size = block_size;
    reader->ctx = ctx;
    reader->buffers[0] = primary;
    /* At tiny block sizes, thread coordination costs more than useful read-ahead. */
    if (block_size < 64 * 1024 ||
        posix_memalign((void **)&reader->buffers[1], alignment, block_size) != 0) return;
    if (pthread_mutex_init(&reader->mutex, NULL) != 0) goto fallback;
    if (pthread_cond_init(&reader->changed, NULL) != 0) {
        pthread_mutex_destroy(&reader->mutex);
        goto fallback;
    }
    if (pthread_create(&reader->thread, NULL, read_ahead_worker, reader) != 0) {
        pthread_cond_destroy(&reader->changed);
        pthread_mutex_destroy(&reader->mutex);
        goto fallback;
    }
    reader->active = 1;
    return;
fallback:
    free(reader->buffers[1]);
    reader->buffers[1] = NULL;
}

/* The current slot remains reserved until read_ahead_release(). */
static ssize_t read_ahead_next(read_ahead_t *reader, unsigned char **buffer) {
    if (!reader->active) {
        if (!reader->ready && !reader->finished) {
            ssize_t n = read_chunk_full(reader->fd, reader->buffers[0], reader->block_size,
                                        reader->block_size, reader->ctx, NULL);
            reader->lengths[0] = n;
            reader->errors[0] = n < 0 ? errno : 0;
            reader->ready = 1;
            reader->finished = n < 0 || (size_t)n < reader->block_size;
        }
        if (!reader->ready) return 0;
        *buffer = reader->buffers[0];
        if (reader->lengths[0] < 0) errno = reader->errors[0];
        return reader->lengths[0];
    }
    pthread_mutex_lock(&reader->mutex);
    while (!reader->ready && !reader->finished)
        pthread_cond_wait(&reader->changed, &reader->mutex);
    ssize_t n = 0;
    int error = 0;
    if (reader->ready) {
        *buffer = reader->buffers[reader->head];
        n = reader->lengths[reader->head];
        error = reader->errors[reader->head];
    }
    pthread_mutex_unlock(&reader->mutex);
    if (n < 0) errno = error;
    return n;
}

static void read_ahead_release(read_ahead_t *reader) {
    if (!reader->active) { reader->ready = 0; return; }
    pthread_mutex_lock(&reader->mutex);
    --reader->ready;
    reader->head = (reader->head + 1) % 2;
    pthread_cond_signal(&reader->changed);
    pthread_mutex_unlock(&reader->mutex);
}

static void read_ahead_stop(read_ahead_t *reader) {
    if (!reader->active) return;
    reader->stop = 1;
    pthread_mutex_lock(&reader->mutex);
    pthread_cond_broadcast(&reader->changed);
    pthread_mutex_unlock(&reader->mutex);
    pthread_join(reader->thread, NULL);
    pthread_cond_destroy(&reader->changed);
    pthread_mutex_destroy(&reader->mutex);
    free(reader->buffers[1]);
    reader->buffers[1] = NULL;
    reader->active = 0;
}

static int write_chunk_full(int fd, const unsigned char *buffer, size_t length,
                            size_t io_limit, write_context_t *ctx) {
    size_t done = 0;
    while (done < length) {
        if (write_cancelled(ctx)) { errno = ECANCELED; return -1; }
        size_t amount = length - done;
        if (amount > io_limit) amount = io_limit;
        ssize_t n = write(fd, buffer + done, amount);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return -1;
        if (n == 0) { errno = EIO; return -1; }
        done += (size_t)n;
    }
    return 0;
}

/* Raw character disks need their native cache-flush ioctl on several Unixes.
 * fsync() is the fallback for block devices and drivers without that ioctl. */
static int flush_disk(int fd) {
    struct stat st;
    if (fstat(fd, &st) != 0) return -1;
    if (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode)) {
        int rc = -1;
#if defined(__APPLE__) && defined(DKIOCSYNCHRONIZECACHE)
        do { rc = ioctl(fd, DKIOCSYNCHRONIZECACHE); } while (rc < 0 && errno == EINTR);
#elif defined(DIOCGFLUSH)
        do { rc = ioctl(fd, DIOCGFLUSH); } while (rc < 0 && errno == EINTR);
#elif defined(DIOCCACHESYNC)
        int force = 0;
        do { rc = ioctl(fd, DIOCCACHESYNC, &force); } while (rc < 0 && errno == EINTR);
#else
        errno = ENOTSUP;
#endif
        if (rc == 0) return 0;
        if (errno != ENOTTY && errno != EINVAL && errno != ENOTSUP &&
            errno != EOPNOTSUPP && errno != ENOSYS) return -1;
    }
    int rc;
    do { rc = fsync(fd); } while (rc < 0 && errno == EINTR);
    return rc;
}

static size_t device_io_limit(int fd, size_t block_size, size_t sector, int reading) {
#if defined(__APPLE__)
    uint64_t limit = 0;
    unsigned long request = reading ? DKIOCGETMAXBYTECOUNTREAD : DKIOCGETMAXBYTECOUNTWRITE;
    if (ioctl(fd, request, &limit) == 0 && limit >= sector && limit < block_size)
        return (size_t)(limit / sector) * sector;
#else
    (void)fd; (void)sector; (void)reading;
#endif
    return block_size;
}

static void start_transfer_progress(write_context_t *ctx, write_state_t state) {
    pthread_mutex_lock(&app.mutex);
    ctx->state = state;
    ctx->start_time = time(NULL);
    ctx->progress = 0;
    ctx->speed = 0;
    ctx->eta = 0;
#ifdef CLOCK_MONOTONIC
    clock_gettime(CLOCK_MONOTONIC, &ctx->mono_start);
    ctx->mono_last_status = ctx->mono_start;
#endif
    snprintf(ctx->message, sizeof(ctx->message), "%s",
             state == STATE_VERIFYING ? "Verifying written data..." : "Writing image...");
    pthread_mutex_unlock(&app.mutex);
    write_status_snapshot(ctx);
}

static void report_transfer_progress(write_context_t *ctx, uint64_t done, int verifying, int force) {
    double elapsed = difftime(time(NULL), ctx->start_time);
#ifdef CLOCK_MONOTONIC
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        if (!force && monotonic_elapsed(&ctx->mono_last_status, &now) < STATUS_UPDATE_NS / 1e9)
            return;
        ctx->mono_last_status = now;
        elapsed = monotonic_elapsed(&ctx->mono_start, &now);
    }
#endif
    pthread_mutex_lock(&app.mutex);
    if (!verifying) ctx->bytes_written = done;
    if (ctx->bytes_total) {
        ctx->progress = 100.0 * (double)done / (double)ctx->bytes_total;
        if (ctx->progress > 100) ctx->progress = 100;
    }
    if (elapsed > 0.001) {
        ctx->speed = (double)done / elapsed;
        ctx->eta = ctx->speed > 0 && done < ctx->bytes_total ?
                   (time_t)((double)(ctx->bytes_total - done) / ctx->speed) : 0;
    }
    char done_text[32], total_text[32];
    format_size(done, done_text, sizeof(done_text));
    if (ctx->bytes_total) {
        format_size(ctx->bytes_total, total_text, sizeof(total_text));
        snprintf(ctx->message, sizeof(ctx->message), "%s: %s / %s",
                 verifying ? "Verifying" : ctx->mode == WRITE_MODE_WINDOWS ? "Writing installer" : "Writing",
                 done_text, total_text);
    } else {
        snprintf(ctx->message, sizeof(ctx->message), "Writing decompressed: %s", done_text);
    }
    pthread_mutex_unlock(&app.mutex);
    write_status_snapshot(ctx);
}

/* Write or byte-verify the source stream, including the zero padding required
 * by the target's logical sectors. Byte counts exclude the final padding. */
static int transfer_chunks(read_ahead_t *reader, int disk_fd, uint64_t capacity,
                           size_t sector, size_t io_limit, unsigned char *compare,
                           uint64_t expected, uint64_t *done) {
    write_context_t *ctx = reader->ctx;
    int verifying = compare != NULL;
    int result = -1;
    *done = 0;
    for (;;) {
        unsigned char *buffer = NULL;
        if (write_cancelled(ctx)) { errno = ECANCELED; break; }
        ssize_t n = read_ahead_next(reader, &buffer);
        if (n < 0) break;
        if (n == 0) {
            if (!*done || (expected && *done != expected)) errno = EIO;
            else result = 0;
            break;
        }
        size_t padded = round_up_sector((size_t)n, sector);
        if (!padded || padded > reader->block_size || *done > capacity ||
            (uint64_t)padded > capacity - *done) { errno = ENOSPC; break; }
        if (expected && (*done > expected || (uint64_t)n > expected - *done)) {
            errno = EIO; break;
        }
        if (padded > (size_t)n) memset(buffer + n, 0, padded - (size_t)n);
        if (verifying) {
            ssize_t disk_read = read_chunk_full(disk_fd, compare, padded, io_limit, ctx, NULL);
            if (disk_read < 0) break;
            if ((size_t)disk_read != padded || memcmp(buffer, compare, padded) != 0) {
                log_message("ERROR", "Verification mismatch at offset %" PRIu64, *done);
                errno = EIO; break;
            }
        } else if (write_chunk_full(disk_fd, buffer, padded, io_limit, ctx) != 0) {
            break;
        }
        uint64_t previous = *done;
        *done += (uint64_t)n;
        read_ahead_release(reader);
        if (!verifying && ctx->sync_writes &&
            *done / (256ULL * 1024 * 1024) != previous / (256ULL * 1024 * 1024) &&
            flush_disk(disk_fd) != 0) break;
        report_transfer_progress(ctx, *done, verifying, 0);
    }
    int saved = errno;
    report_transfer_progress(ctx, *done, verifying, 1);
    errno = saved;
    return result;
}

static int same_source(const struct stat *a, const struct stat *b) {
    if (!S_ISREG(b->st_mode) || a->st_dev != b->st_dev || a->st_ino != b->st_ino ||
        a->st_size != b->st_size || a->st_mtime != b->st_mtime || a->st_ctime != b->st_ctime)
        return 0;
#if defined(__APPLE__)
    return a->st_mtimespec.tv_nsec == b->st_mtimespec.tv_nsec &&
           a->st_ctimespec.tv_nsec == b->st_ctimespec.tv_nsec;
#elif defined(__linux__)
    return a->st_mtim.tv_nsec == b->st_mtim.tv_nsec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
#else
    return 1;
#endif
}

static void source_identity(const struct stat *st, char *out, size_t len) {
    long mtime_ns = 0, ctime_ns = 0;
#if defined(__APPLE__)
    mtime_ns = st->st_mtimespec.tv_nsec;
    ctime_ns = st->st_ctimespec.tv_nsec;
#elif defined(__linux__)
    mtime_ns = st->st_mtim.tv_nsec;
    ctime_ns = st->st_ctim.tv_nsec;
#endif
    snprintf(out, len, "%" PRIu64 ":%" PRIu64 ":%" PRIu64 ":%" PRIdMAX ":%ld:%" PRIdMAX ":%ld",
             (uint64_t)st->st_dev, (uint64_t)st->st_ino, (uint64_t)st->st_size,
             (intmax_t)st->st_mtime, mtime_ns, (intmax_t)st->st_ctime, ctime_ns);
}

static int target_is_unsafe(const char *device) {
#if defined(__linux__)
    return target_has_critical_mount_linux(device);
#else
    return target_has_critical_mount_portable(device);
#endif
}

static int source_is_on_target(int image_fd, const char *device) {
#if defined(__linux__)
    struct stat st;
    if (fstat(image_fd, &st) != 0) return 1;
    return linux_target_contains_dev(device, st.st_dev) != 0;
#elif defined(__NetBSD__)
    struct statvfs fs;
    if (fstatvfs(image_fd, &fs) != 0) return 1;
    if (!strcmp(fs.f_fstypename, "zfs")) return bsd_active_zpool_unsafe(device);
    return !strncmp(fs.f_mntfromname, "/dev/", 5) &&
           bsd_mount_relationship(device, fs.f_mntfromname) != 0;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__DragonFly__) || defined(__OpenBSD__)
    struct statfs fs;
    if (fstatfs(image_fd, &fs) != 0) return 1;
    if (source_matches_whole_disk(device, fs.f_mntfromname)) return 1;
#if defined(__APPLE__)
    if (!strncmp(fs.f_mntfromname, "/dev/disk", 9)) {
        char *listing = malloc(256 * 1024);
        if (!listing) return 1;
        const char *args[] = {"diskutil", "list", NULL};
        int unsafe = run_cmdv_capture(args, listing, 256 * 1024) != 0 ||
                     macos_mount_relationship(listing, device, fs.f_mntfromname) != 0;
        free(listing);
        return unsafe;
    }
#else
    if (!strcmp(fs.f_fstypename, "zfs")) return bsd_active_zpool_unsafe(device);
    if (!strncmp(fs.f_mntfromname, "/dev/", 5))
        return bsd_mount_relationship(device, fs.f_mntfromname) != 0;
#endif
    return 0;
#else
    (void)image_fd; (void)device;
    return 1;
#endif
}

static int target_matches_fd(int fd, const device_t *expected, uint32_t sector) {
    struct stat st;
    uint64_t capacity;
    uint32_t actual_sector;
    if (fstat(fd, &st) != 0 || !(S_ISBLK(st.st_mode) || S_ISCHR(st.st_mode)) ||
        (uint64_t)st.st_ino != expected->node_inode ||
        (uint64_t)st.st_rdev != expected->node_rdev ||
        get_disk_geometry(fd, &capacity, &actual_sector) != 0 ||
        capacity != expected->size || actual_sector != sector) return 0;
#if defined(__linux__) && defined(BLKGETDISKSEQ)
    uint64_t sequence;
    if (expected->disk_sequence && ioctl(fd, BLKGETDISKSEQ, &sequence) == 0 &&
        sequence != expected->disk_sequence) return 0;
#endif
#if defined(__APPLE__)
    uint32_t writable = 0;
    if (ioctl(fd, DKIOCISWRITABLE, &writable) == 0 && !writable) return 0;
#endif
    return 1;
}

/* Windows installation media uses the same UEFI FAT32 layout on every host.
 * Prepare and validate a regular filesystem image before opening the USB disk.
 * See Microsoft's USB installation guidance and UEFI 2.10 removable boot rules.
 */
#define WINDOWS_ALIGNMENT UINT64_C(1048576)
#define FAT32_MAX_FILE UINT32_MAX
#define WINDOWS_WORKER_ARG "--prepare-windows-volume"

typedef struct {
    uint64_t bytes;
    uint64_t entries;
    int oversized;
} windows_tree_size_t;

typedef struct {
    int fd;
    uint64_t size;
    struct stat identity;
} windows_volume_t;

static uint16_t read_le16(const unsigned char *p) { return (uint16_t)p[0] | (uint16_t)p[1] << 8; }
static uint32_t read_le32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int has_workspace_space(const char *path, uint64_t bytes) {
    struct statvfs space;
    if (statvfs(path, &space) != 0 || !space.f_frsize) return 0;
    return (uint64_t)space.f_bavail >= bytes / space.f_frsize + (bytes % space.f_frsize != 0);
}

static int path_join(char out[MAX_PATH_LEN], const char *base, const char *name) {
    int length = snprintf(out, MAX_PATH_LEN, "%s/%s", base, name);
    return length > 0 && length < MAX_PATH_LEN ? 0 : -1;
}

/* Windows media uses case-insensitive filesystem names. Reject ambiguous paths
 * and follow neither symlinks nor special files from an extracted ISO. */
static int windows_child(char out[MAX_PATH_LEN], const char *directory, const char *name, int is_dir) {
    DIR *dir = opendir(directory);
    if (!dir) return -1;
    int matches = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcasecmp(entry->d_name, name)) continue;
        if (++matches > 1 || path_join(out, directory, entry->d_name) != 0) { matches = -1; break; }
    }
    closedir(dir);
    struct stat st;
    if (matches != 1 || lstat(out, &st) != 0 ||
        (is_dir ? !S_ISDIR(st.st_mode) : (!S_ISREG(st.st_mode) || st.st_size <= 0))) return -1;
    return 0;
}

/* PE/COFF machine and EFI application subsystem must agree with the UEFI
 * removable-media filename. Firmware performs its own signature validation. */
static int valid_efi_application(const char *path, uint16_t machine) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    unsigned char dos[64], pe[24 + 70];
    int valid = 0;
    if (pread(fd, dos, sizeof(dos), 0) == sizeof(dos) && !memcmp(dos, "MZ", 2)) {
        uint32_t offset = read_le32(dos + 60);
        if (offset >= sizeof(dos) && pread(fd, pe, sizeof(pe), (off_t)offset) == sizeof(pe) &&
            !memcmp(pe, "PE\0\0", 4) && read_le16(pe + 4) == machine && read_le16(pe + 20) >= 70 &&
            (read_le16(pe + 24) == 0x10b || read_le16(pe + 24) == 0x20b) &&
            read_le16(pe + 24 + 68) == 10) valid = 1;
    }
    close(fd);
    return valid;
}

static int read_wim_part(const char *path, unsigned char guid[16], unsigned *part, unsigned *total) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    unsigned char header[208];
    ssize_t n = pread(fd, header, sizeof(header), 0);
    close(fd);
    if (n != sizeof(header) || memcmp(header, "MSWIM\0\0\0", 8) || read_le32(header + 8) < sizeof(header)) return -1;
    memcpy(guid, header + 24, 16);
    *part = read_le16(header + 40);
    *total = read_le16(header + 42);
    return *part && *total && *part <= *total ? 0 : -1;
}

static int valid_wim_parts(const char *sources, const char *install, int kind) {
    unsigned char guid[16], other[16];
    unsigned part, count;
    if (read_wim_part(install, guid, &part, &count) || part != 1 || (kind != 2 && count != 1)) return 0;
    for (unsigned i = 2; i <= count; ++i) {
        char name[32], path[MAX_PATH_LEN];
        unsigned actual, total;
        snprintf(name, sizeof(name), "install%u.swm", i);
        if (windows_child(path, sources, name, 0) || read_wim_part(path, other, &actual, &total) ||
            actual != i || total != count || memcmp(guid, other, sizeof(guid))) return 0;
    }
    return 1;
}

static int windows_boot_files(const char *tree, char sources[MAX_PATH_LEN],
                              char install[MAX_PATH_LEN], int *install_kind,
                              char efi_name[32]) {
    char efi[MAX_PATH_LEN], boot[MAX_PATH_LEN], path[MAX_PATH_LEN];
    if (windows_child(sources, tree, "sources", 1) ||
        windows_child(path, sources, "boot.wim", 0) || !valid_wim_parts(sources, path, 0) ||
        windows_child(efi, tree, "efi", 1) || windows_child(boot, efi, "boot", 1)) return -1;
    const char *loaders[] = {"bootx64.efi", "bootaa64.efi", "bootia32.efi", NULL};
    const uint16_t machines[] = {0x8664, 0xaa64, 0x014c};
    int found = 0;
    for (int i = 0; loaders[i]; ++i) {
        if (windows_child(path, boot, loaders[i], 0) == 0 && valid_efi_application(path, machines[i])) {
            snprintf(efi_name, 32, "%s", loaders[i]);
            found = 1;
            break;
        }
    }
    if (!found || (windows_child(path, tree, "setup.exe", 0) &&
                   windows_child(path, sources, "setup.exe", 0))) return -1;
    const char *images[] = {"install.wim", "install.esd", "install.swm", NULL};
    found = 0;
    for (int i = 0; images[i]; ++i) {
        if (windows_child(path, sources, images[i], 0) != 0) continue;
        if (found++) return -1;
        snprintf(install, MAX_PATH_LEN, "%s", path);
        *install_kind = i;
    }
    return found == 1 && valid_wim_parts(sources, install, *install_kind) ? 0 : -1;
}

static int valid_fat_name(const char *name) {
    size_t len = strlen(name);
    if (!len || name[len - 1] == ' ' || name[len - 1] == '.') return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
        if (*p < 32 || strchr("\\/:*?\"<>|", *p)) return 0;
    return 1;
}

static int windows_tree_size(const char *directory, const char *large_install,
                             windows_tree_size_t *size, unsigned depth) {
    if (depth > 64) { errno = ELOOP; return -1; }
    DIR *dir = opendir(directory);
    if (!dir) return -1;
    struct dirent *entry;
    int result = 0;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) { if (errno) result = -1; break; }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        char path[MAX_PATH_LEN];
        struct stat st;
        if (!valid_fat_name(entry->d_name) || path_join(path, directory, entry->d_name) ||
            lstat(path, &st) != 0 || size->entries == UINT64_MAX) { result = -1; break; }
        ++size->entries;
        if (S_ISDIR(st.st_mode)) result = windows_tree_size(path, large_install, size, depth + 1);
        else if (S_ISREG(st.st_mode) && st.st_size >= 0 && st.st_nlink == 1) {
            uint64_t bytes = (uint64_t)st.st_size;
            if (bytes > FAT32_MAX_FILE && (!large_install || strcmp(path, large_install))) size->oversized = 1;
            if (bytes > UINT64_MAX - size->bytes) result = -1;
            else size->bytes += bytes;
        } else result = -1;
        if (result) break;
    }
    closedir(dir);
    return result;
}

/* These commands run only in the non-root preparation process. The regular
 * package-manager directories cover Linux, the BSDs, MacPorts and Homebrew. */
static int user_tool(const char *name, char out[PATH_MAX]) {
    if (geteuid() == 0 || strchr(name, '/')) return -1;
    const char *path = getenv("PATH");
    if (path) {
        do {
            const char *end = strchr(path, ':');
            size_t len = end ? (size_t)(end - path) : strlen(path);
            if (len && len < PATH_MAX && path[0] == '/') {
                int n = snprintf(out, PATH_MAX, "%.*s/%s", (int)len, path, name);
                if (n > 0 && n < PATH_MAX && access(out, X_OK) == 0) return 0;
            }
            if (!end) break;
            path = end + 1;
        } while (1);
    }
    const char *extra[] = {"/opt/homebrew/bin", "/opt/local/bin", "/usr/pkg/bin", "/usr/local/bin",
                           "/usr/local/lib/uniximage-gtk/bin", "/usr/bin", "/bin", NULL};
    for (int i = 0; extra[i]; ++i) {
        snprintf(out, PATH_MAX, "%s/%s", extra[i], name);
        if (access(out, X_OK) == 0) return 0;
    }
    const char *home = getenv("HOME");
    if (home && home[0] == '/') {
        int n = snprintf(out, PATH_MAX, "%s/.local/bin/%s", home, name);
        if (n > 0 && n < PATH_MAX && access(out, X_OK) == 0) return 0;
    }
    return -1;
}

static int stage_command(const char *const argv[], int input, int silent) {
    char executable[PATH_MAX];
    if (user_tool(argv[0], executable)) { errno = ENOENT; return -1; }
    int nullfd = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (nullfd < 0) return -1;
    extern char **environ;
    pid_t pid;
    int rc = spawn_redirected(executable, argv, environ, input >= 0 ? input : nullfd,
                              silent ? nullfd : -1, -1, &pid);
    close(nullfd);
    if (rc) return -1;
    int status;
    while (waitpid(pid, &status, 0) < 0) { if (errno != EINTR) return -1; }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

static void stage_message(const char *message) {
    printf("UnixImage stage: %s\n", message);
    fflush(stdout);
}

static int stage_error(const char *message) {
    stage_message(message);
    return 1;
}

static int source_uses_udf(int fd) {
    unsigned char descriptor[2048];
    for (int block = 16; block < 256; ++block) {
        if (pread(fd, descriptor, sizeof(descriptor), (off_t)block * 2048) != sizeof(descriptor)) break;
        if (!memcmp(descriptor + 1, "NSR02", 5) || !memcmp(descriptor + 1, "NSR03", 5)) return 1;
    }
    return 0;
}

/* Some systems do not expose an inherited regular file via /dev/fd/0. In that
 * case copy the retained ISO descriptor to the private workspace once. */
static int copy_retained_iso(const char *work, char out[MAX_PATH_LEN]) {
    if (path_join(out, work, "source.iso")) return -1;
    int fd = open(out, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    unsigned char *buffer = malloc(DEFAULT_BLOCK_SIZE);
    uint64_t offset = 0;
    int result = buffer ? 0 : -1;
    while (!result) {
        ssize_t n = pread(STDIN_FILENO, buffer, DEFAULT_BLOCK_SIZE, (off_t)offset);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { result = -1; break; }
        if (!n) break;
        size_t written = 0;
        while (written < (size_t)n) {
            ssize_t count = write(fd, buffer + written, (size_t)n - written);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) { result = -1; break; }
            written += (size_t)count;
        }
        offset += (uint64_t)n;
    }
    free(buffer);
    if (close(fd) != 0) result = -1;
    return result;
}

static int stage_iso_path(const char *work, char out[MAX_PATH_LEN]) {
    int fd = open("/dev/fd/0", O_RDONLY | O_CLOEXEC);
    struct stat input_stat, fd_stat;
    if (fd >= 0) {
        int same = fstat(STDIN_FILENO, &input_stat) == 0 && fstat(fd, &fd_stat) == 0 &&
                   S_ISREG(fd_stat.st_mode) && input_stat.st_ino == fd_stat.st_ino &&
                   input_stat.st_dev == fd_stat.st_dev;
        close(fd);
        if (same) { snprintf(out, MAX_PATH_LEN, "/dev/fd/0"); return 0; }
    }
    return copy_retained_iso(work, out);
}

static int split_windows_image(const char *work, const char *sources, const char *install,
                               int kind, unsigned part_mib) {
    char tool[PATH_MAX], wim[MAX_PATH_LEN], swm[MAX_PATH_LEN], part[16];
    if (user_tool("wimlib-imagex", tool) || path_join(swm, sources, "install.swm")) return -1;
    const char *source = install;
    if (kind == 1) {
        stage_message("Converting oversized install.esd to WIM…");
        if (path_join(wim, work, "install.wim")) return -1;
        const char *export_args[] = {"wimlib-imagex", "export", install, "all", wim, "--compress=LZX", NULL};
        if (stage_command(export_args, -1, 1)) return -1;
        source = wim;
    }
    snprintf(part, sizeof(part), "%u", part_mib);
    stage_message("Splitting the installation image for FAT32…");
    const char *split_args[] = {"wimlib-imagex", "split", source, swm, part, "--check", NULL};
    if (stage_command(split_args, -1, 1)) return -1;
    struct stat st;
    if (lstat(swm, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        (uint64_t)st.st_size > FAT32_MAX_FILE) return -1;
    if (unlink(install) != 0) return -1;
    if (kind == 1 && unlink(wim) != 0) return -1;
    return 0;
}

static int copy_windows_to_fat(const char *tree, const char *volume) {
    DIR *dir = opendir(tree);
    if (!dir) return -1;
    size_t used = 6, capacity = 32;
    const char **args = calloc(capacity, sizeof(*args));
    if (!args) { closedir(dir); return -1; }
    args[0] = "mcopy"; args[1] = "-i"; args[2] = volume; args[3] = "-s";
    /* mtools 4.0.31/4.0.32 can crash when batch mode is used (Debian #990486).
     * Regular recursive copying works with both older and current releases. */
    args[4] = "-Q"; args[5] = "-m";
    struct dirent *entry;
    int rc = 0;
    while ((entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (used + 2 >= capacity) {
            if (capacity > 65536) { rc = -1; break; }
            capacity *= 2;
            const char **grown = realloc(args, capacity * sizeof(*args));
            if (!grown) { rc = -1; break; }
            args = grown;
        }
        char path[MAX_PATH_LEN];
        if (path_join(path, tree, entry->d_name)) { rc = -1; break; }
        args[used] = strdup(path);
        if (!args[used]) { rc = -1; break; }
        ++used;
    }
    closedir(dir);
    args[used] = "::/"; args[used + 1] = NULL;
    if (!rc) rc = stage_command(args, -1, 1);
    for (size_t i = 6; i < used; ++i) free((void *)args[i]);
    free(args);
    return rc;
}

static void put_le32(unsigned char *p, uint32_t n) {
    for (int i = 0; i < 4; ++i) p[i] = (unsigned char)(n >> (8 * i));
}
static void put_le64(unsigned char *p, uint64_t n) {
    for (int i = 0; i < 8; ++i) p[i] = (unsigned char)(n >> (8 * i));
}

static int valid_windows_volume(int fd, uint64_t size, uint32_t sector) {
    unsigned char bpb[512];
    if (!size || size % sector || size / sector > UINT32_MAX ||
        pread(fd, bpb, sizeof(bpb), 0) != sizeof(bpb)) return 0;
    uint32_t reserved = read_le16(bpb + 14), fats = bpb[16], fat_sectors = read_le32(bpb + 36);
    uint64_t metadata = (uint64_t)reserved + (uint64_t)fats * fat_sectors;
    uint64_t sectors = size / sector;
    return read_le16(bpb + 11) == sector && bpb[13] && !(bpb[13] & (bpb[13] - 1)) &&
           sector * bpb[13] <= 32768 && reserved && fats && fat_sectors && metadata < sectors &&
           (sectors - metadata) / bpb[13] >= 65525 && read_le16(bpb + 17) == 0 &&
           read_le16(bpb + 22) == 0 && read_le32(bpb + 28) == WINDOWS_ALIGNMENT / sector &&
           read_le32(bpb + 32) == sectors && bpb[510] == 0x55 && bpb[511] == 0xaa;
}

static int parse_unsigned(const char *value, uint64_t *number) {
    char *end;
    if (!value || !isdigit((unsigned char)value[0])) return -1;
    errno = 0;
    unsigned long long parsed = strtoull(value, &end, 10);
    if (errno || *end) return -1;
    *number = (uint64_t)parsed;
    return 0;
}

/* The parent owns the output inode. This mode never accepts a device and
 * refuses to run with root privileges, even when called directly. */
static int prepare_windows_volume_main(int argc, char **argv) {
    uint64_t max_size, sector_arg;
    if (geteuid() == 0 || argc != 6 || parse_unsigned(argv[4], &max_size) ||
        parse_unsigned(argv[5], &sector_arg) || (sector_arg != 512 && sector_arg != 1024 &&
        sector_arg != 2048 && sector_arg != 4096)) return 2;
    uint32_t sector = (uint32_t)sector_arg;
    const char *work = argv[2], *volume = argv[3];
    char tree[MAX_PATH_LEN], iso[MAX_PATH_LEN], sources[MAX_PATH_LEN], install[MAX_PATH_LEN], loader[32];
    char executable[PATH_MAX];
    const char *archive = user_tool("7zz", executable) == 0 ? "7zz" : "7z";
    if (user_tool(archive, executable) || user_tool("mformat", executable) ||
        user_tool("mcopy", executable) || user_tool("mdir", executable))
        return stage_error("Windows mode requires 7-Zip and mtools; install the Windows media dependencies.");
    struct stat input;
    if (fstat(STDIN_FILENO, &input) || !S_ISREG(input.st_mode) || input.st_size <= 0 ||
        path_join(tree, work, "files") || mkdir(tree, 0700)) return stage_error("Cannot create the ISO workspace.");
    if (!has_workspace_space(work, (uint64_t)input.st_size))
        return stage_error("Not enough temporary space to extract the ISO.");
    /* The archive and mtools never run as administrator. Keep their configuration
     * and temporary output in the private staging directory. */
    setenv("HOME", work, 1);
    setenv("TMPDIR", work, 1);
    setenv("MTOOLSRC", "/dev/null", 1);
    stage_message("Reading Windows ISO…");
    if (stage_iso_path(work, iso)) return stage_error("Cannot read the retained ISO file.");
    if (!has_workspace_space(work, (uint64_t)input.st_size))
        return stage_error("Not enough temporary space to extract the retained ISO.");
    char output_arg[MAX_PATH_LEN + 4];
    snprintf(output_arg, sizeof(output_arg), "-o%s", tree);
    const char *extract[] = {archive, "x", source_uses_udf(STDIN_FILENO) ? "-tUdf" : "-tIso",
                             "-y", "-bso0", "-bsp0", output_arg, iso, NULL};
    if (lseek(STDIN_FILENO, 0, SEEK_SET) < 0) return stage_error("Cannot rewind the Windows ISO.");
    if (stage_command(extract, STDIN_FILENO, 1)) {
        /* Older archive tools on systems with fdesc device nodes can reject
         * an inherited regular file even though opening /dev/fd/0 succeeds. */
        if (strcmp(iso, "/dev/fd/0")) return stage_error("7-Zip could not extract the Windows ISO.");
        stage_message("Preparing a temporary ISO copy for the archive reader…");
        const char *clear[] = {"rm", "-rf", tree, NULL};
        if (stage_command(clear, -1, 1) || mkdir(tree, 0700) ||
            !has_workspace_space(work, (uint64_t)input.st_size) || copy_retained_iso(work, iso) ||
            !has_workspace_space(work, (uint64_t)input.st_size) || stage_command(extract, STDIN_FILENO, 1))
            return stage_error("7-Zip could not read the staged Windows ISO.");
    }
    if (strcmp(iso, "/dev/fd/0")) unlink(iso);
    int kind = 0;
    if (windows_boot_files(tree, sources, install, &kind, loader))
        return stage_error("ISO is missing Windows setup, installation image, or a removable-media UEFI bootloader.");
    windows_tree_size_t tree_size = {0};
    if (windows_tree_size(tree, kind < 2 ? install : NULL, &tree_size, 0) || tree_size.oversized)
        return stage_error("ISO contains unsupported file names, links, or non-install files larger than FAT32 allows.");
    struct stat installation;
    if (lstat(install, &installation) || installation.st_size <= 0) return stage_error("Cannot read Windows installation image.");
    if ((uint64_t)installation.st_size > FAT32_MAX_FILE) {
        if (kind == 2 || user_tool("wimlib-imagex", executable))
            return stage_error("Oversized Windows installation image; install wimlib to split WIM/ESD media.");
        if (!has_workspace_space(work, (uint64_t)installation.st_size))
            return stage_error("Not enough temporary space to split the Windows installation image.");
        if (split_windows_image(work, sources, install, kind, 3800))
            return stage_error("Could not split the Windows installation image into FAT32-compatible parts.");
        if (windows_boot_files(tree, sources, install, &kind, loader) || kind != 2)
            return stage_error("Windows split image is missing or invalid.");
    }
    tree_size = (windows_tree_size_t){0};
    if (windows_tree_size(tree, NULL, &tree_size, 0) || tree_size.oversized)
        return stage_error("Windows media still contains a file larger than FAT32 allows.");
    if (tree_size.bytes > max_size || tree_size.entries > UINT64_MAX / 32768)
        return stage_error("Target is too small for the Windows installation files.");
    uint64_t overhead = tree_size.bytes / 25 + tree_size.entries * 32768 + 64 * WINDOWS_ALIGNMENT;
    if (overhead > max_size - tree_size.bytes || tree_size.bytes + overhead > UINT64_MAX - WINDOWS_ALIGNMENT)
        return stage_error("Target is too small for a FAT32 Windows installer.");
    uint64_t volume_size = (tree_size.bytes + overhead + WINDOWS_ALIGNMENT - 1) / WINDOWS_ALIGNMENT * WINDOWS_ALIGNMENT;
    uint64_t minimum = ((uint64_t)sector * 70000 + WINDOWS_ALIGNMENT - 1) / WINDOWS_ALIGNMENT * WINDOWS_ALIGNMENT;
    if (volume_size < minimum) volume_size = minimum;
    if (volume_size > max_size || volume_size / sector > UINT32_MAX)
        return stage_error("Target cannot fit the required FAT32 partition.");
    if (!has_workspace_space(work, volume_size))
        return stage_error("Not enough temporary space for the FAT32 installer.");
    int fd = open(volume, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
        st.st_uid != geteuid() || ftruncate(fd, (off_t)volume_size)) {
        if (fd >= 0) close(fd);
        return stage_error("Cannot allocate the FAT32 staging image.");
    }
    close(fd);
    char sectors[32], sector_size[16], size_code[16], hidden[16], cluster[16];
    unsigned code = 0;
    for (uint32_t n = sector; n > 128; n >>= 1) ++code;
    unsigned cluster_sectors = volume_size >= 70000ULL * 4096 ? 4096 / sector : 1;
    snprintf(sectors, sizeof(sectors), "%" PRIu64, volume_size / sector);
    snprintf(sector_size, sizeof(sector_size), "%u", sector);
    snprintf(size_code, sizeof(size_code), "%u", code);
    snprintf(hidden, sizeof(hidden), "%" PRIu64, WINDOWS_ALIGNMENT / sector);
    snprintf(cluster, sizeof(cluster), "%u", cluster_sectors);
    stage_message("Creating FAT32 Windows installer…");
    const char *format[] = {"mformat", "-i", volume, "-F", "-S", size_code, "-M", sector_size,
                            "-T", sectors, "-H", hidden, "-c", cluster, "-v", "WINUSB", "::", NULL};
    if (stage_command(format, -1, 1)) return stage_error("Cannot format the FAT32 staging image.");
    if (copy_windows_to_fat(tree, volume)) return stage_error("Cannot copy the Windows files into the FAT32 staging image.");
    stage_message("Checking Windows installer files…");
    char boot_path[128], install_path[128];
    snprintf(boot_path, sizeof(boot_path), "::/efi/boot/%s", loader);
    snprintf(install_path, sizeof(install_path), "::/sources/%s", kind == 0 ? "install.wim" : kind == 1 ? "install.esd" : "install.swm");
    const char *check[] = {"mdir", "-i", volume, "::/sources/boot.wim", boot_path, install_path, NULL};
    fd = open(volume, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    int valid = fd >= 0 && valid_windows_volume(fd, volume_size, sector) && stage_command(check, -1, 1) == 0;
    if (fd >= 0) close(fd);
    if (!valid) return stage_error("FAT32 structure or Windows boot files failed validation.");
    stage_message("Windows installer is ready to write.");
    return 0;
}

/* Preparation subprocesses have a separate process group so cancellation also
 * interrupts archive extraction and WIM splitting. The child performs only
 * descriptor and credential operations before exec enters the new process. */
static int staging_account(uid_t *uid, gid_t *gid, char home[MAX_PATH_LEN]) {
    *uid = geteuid(); *gid = getegid();
    home[0] = '\0';
    const char *value = getenv("SUDO_UID");
    if (!value) value = getenv("PKEXEC_UID");
    struct passwd record, *account = NULL;
    char buffer[16384];
    uint64_t id;
    if (*uid != 0) {
        if (getpwuid_r(*uid, &record, buffer, sizeof(buffer), &account) == 0 && account && account->pw_dir)
            snprintf(home, MAX_PATH_LEN, "%s", account->pw_dir);
        return 0;
    }
    if (value && parse_unsigned(value, &id) == 0 && id && id <= UINT32_MAX)
        (void)getpwuid_r((uid_t)id, &record, buffer, sizeof(buffer), &account);
    if (!account && getenv("DOAS_USER"))
        (void)getpwnam_r(getenv("DOAS_USER"), &record, buffer, sizeof(buffer), &account);
    if (!account || account->pw_uid == 0)
        (void)getpwnam_r("nobody", &record, buffer, sizeof(buffer), &account);
    if (!account || account->pw_uid == 0) { errno = EACCES; return -1; }
    *uid = account->pw_uid; *gid = account->pw_gid;
    if (account->pw_dir) snprintf(home, MAX_PATH_LEN, "%s", account->pw_dir);
    return 0;
}

static pid_t spawn_stage_process(const char *path, char *const argv[], char *const env[],
                                 uid_t uid, gid_t gid, int input, int output) {
    int drop = geteuid() == 0;
    pid_t pid = fork();
    if (pid != 0) {
        if (pid > 0) (void)setpgid(pid, pid);
        return pid;
    }
    if (setpgid(0, 0) || (input >= 0 && dup2(input, STDIN_FILENO) < 0) ||
        (output >= 0 && (dup2(output, STDOUT_FILENO) < 0 || dup2(output, STDERR_FILENO) < 0))) _exit(126);
    if (drop && (setgroups(1, &gid) || setgid(gid) || setuid(uid) || geteuid() == 0)) _exit(126);
    execve(path, argv, env);
    _exit(127);
}

static int wait_stage_process(pid_t pid, int fd, write_context_t *ctx) {
    char line[512] = "", last[512] = "", detail[256] = "";
    size_t used = 0;
    int status = 0, ended = 0, cancelled = 0, polls = 0;
    if (fd >= 0) {
        int flags = fcntl(fd, F_GETFL);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
            kill(-pid, SIGKILL); close(fd);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            return -1;
        }
    }
    while (!ended) {
        if (ctx && write_cancelled(ctx)) {
            if (!cancelled) { kill(-pid, SIGTERM); cancelled = 1; }
            if (++polls >= 10) kill(-pid, SIGKILL);
        }
        if (fd >= 0) {
            char chunk[512];
            ssize_t n;
            while ((n = read(fd, chunk, sizeof(chunk))) > 0) {
                for (ssize_t i = 0; i < n; ++i) {
                    if (chunk[i] == '\n' || chunk[i] == '\r') {
                        line[used] = '\0';
                        const char *prefix = "UnixImage stage: ";
                        if (!strncmp(line, prefix, strlen(prefix))) {
                            snprintf(last, sizeof(last), "%s", line + strlen(prefix));
                            if (ctx && !cancelled) set_write_status(ctx, STATE_PREPARING, 0, "%s", last);
                        } else if (used) {
                            snprintf(detail, sizeof(detail), "%.*s", (int)sizeof(detail) - 1, line);
                            log_message("INFO", "%s", line);
                        }
                        used = 0;
                    } else if (used + 1 < sizeof(line)) line[used++] = chunk[i];
                }
                if (ctx && write_cancelled(ctx)) break;
            }
        }
        pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) ended = 1;
        else if (done < 0 && errno != EINTR) { status = -1; ended = 1; }
        else { struct timespec pause = {0, 100000000L}; nanosleep(&pause, NULL); }
    }
    if (fd >= 0) close(fd);
    /* A failed or cancelled child must not leave descendant tools running. */
    if (cancelled || status == -1 || !WIFEXITED(status) || WEXITSTATUS(status)) {
        (void)kill(-pid, SIGKILL);
        if (ctx && !cancelled) set_write_status(ctx, STATE_ERROR, -1, "%s%s%s",
            last[0] ? last : "Windows media preparation failed. Check 7-Zip, mtools and wimlib.",
            detail[0] ? " " : "", detail);
        return -1;
    }
    return 0;
}

static void cleanup_windows_work(const char *work, uid_t uid, gid_t gid) {
    char *const args[] = {"rm", "-rf", (char *)work, NULL};
    int nullfd = open("/dev/null", O_WRONLY | O_CLOEXEC);
    pid_t pid = spawn_stage_process("/bin/rm", args, trusted_env, uid, gid, -1, nullfd);
    if (nullfd >= 0) close(nullfd);
    if (pid > 0) (void)wait_stage_process(pid, -1, NULL);
    if (rmdir(work) != 0 && errno != ENOENT)
        log_message("ERROR", "Cannot remove temporary workspace %s: %s", work, strerror(errno));
}

static int prepare_windows_volume(int image_fd, const device_t *target, write_context_t *ctx,
                                  windows_volume_t *volume) {
    volume->fd = -1;
    uint32_t sector = target->sector_size;
    if ((sector != 512 && sector != 1024 && sector != 2048 && sector != 4096) ||
        target->size % sector || target->size <= 2 * WINDOWS_ALIGNMENT || target->size > INT64_MAX) {
        set_write_error(ctx, EINVAL, "Unsupported Windows installer target geometry");
        return -1;
    }
    if (!app_exe_path[0]) { set_write_error(ctx, ENOENT, "Cannot resolve the preparation executable"); return -1; }
    uid_t uid; gid_t gid;
    char home[MAX_PATH_LEN];
    if (staging_account(&uid, &gid, home)) { set_write_error(ctx, errno, "Cannot select an unprivileged preparation account"); return -1; }
    char parent[MAX_PATH_LEN] = "/var/tmp/uniximage-windows-XXXXXX", work[MAX_PATH_LEN], image[MAX_PATH_LEN];
    if (!mkdtemp(parent)) {
        snprintf(parent, sizeof(parent), "/tmp/uniximage-windows-XXXXXX");
        if (!mkdtemp(parent)) { set_write_error(ctx, errno, "Cannot create Windows workspace"); return -1; }
    }
    int result = -1, owns_work = 0;
    if (path_join(work, parent, "work") || path_join(image, parent, "volume.img") ||
        chmod(parent, 0711) || mkdir(work, 0700)) goto cleanup;
    owns_work = 1;
    if (geteuid() == 0 && chown(work, uid, gid)) goto cleanup;
    volume->fd = open(image, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (volume->fd < 0 || (geteuid() == 0 && fchown(volume->fd, uid, gid))) goto cleanup;
    char max_size[32], sector_text[16];
    snprintf(max_size, sizeof(max_size), "%" PRIu64, target->size - 2 * WINDOWS_ALIGNMENT);
    snprintf(sector_text, sizeof(sector_text), "%u", sector);
    char *const args[] = {app_exe_path, WINDOWS_WORKER_ARG, work, image, max_size, sector_text, NULL};
    /* The PATH can include a user package environment because the child drops
     * all root credentials before executing any of its programs. */
    char path_env[16384];
    const char *path = cli_windows_tool_path ? cli_windows_tool_path : getenv("PATH");
    snprintf(path_env, sizeof(path_env), "PATH=%.8192s:/opt/homebrew/bin:/opt/local/bin:/usr/pkg/bin:/usr/local/bin:/usr/local/lib/uniximage-gtk/bin:/usr/bin:/bin:%s/.local/bin", path ? path : "", home[0] ? home : "/nonexistent");
    char *const environment[] = {path_env, "LANG=en_US.UTF-8", "LC_NUMERIC=C", NULL};
    int pipefd[2];
    if (make_pipe(pipefd)) goto cleanup;
    pid_t pid = spawn_stage_process(app_exe_path, args, environment, uid, gid, image_fd, pipefd[1]);
    close(pipefd[1]);
    if (pid < 0) { close(pipefd[0]); goto cleanup; }
    if (wait_stage_process(pid, pipefd[0], ctx)) goto cleanup;
    if (geteuid() == 0 && fchown(volume->fd, 0, 0)) goto cleanup;
    struct stat st;
    if (fstat(volume->fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_nlink != 1 ||
        (uint64_t)st.st_size > target->size - 2 * WINDOWS_ALIGNMENT ||
        !valid_windows_volume(volume->fd, (uint64_t)st.st_size, sector)) goto cleanup;
    volume->size = (uint64_t)st.st_size;
    result = 0;
cleanup:
    if (owns_work) cleanup_windows_work(work, uid, gid);
    if (volume->fd >= 0) (void)unlink(image);
    (void)rmdir(parent);
    if (!result && fstat(volume->fd, &volume->identity) != 0) result = -1;
    if (result) {
        if (volume->fd >= 0) close(volume->fd);
        volume->fd = -1;
        if (!write_cancelled(ctx) && ctx->state != STATE_ERROR)
            set_write_error(ctx, errno ? errno : EIO, "Cannot prepare Windows installer workspace");
    }
    return result;
}

static uint32_t gpt_crc32(const unsigned char *data, size_t length) {
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1)));
    }
    return ~crc;
}

static int random_guid(unsigned char guid[16]) {
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t used = 0;
    while (used < 16) {
        ssize_t n = read(fd, guid + used, 16 - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close(fd); return -1; }
        used += (size_t)n;
    }
    close(fd);
    guid[7] = (guid[7] & 0x0f) | 0x40; /* GPT GUID fields are little endian. */
    guid[8] = (guid[8] & 0x3f) | 0x80;
    return 0;
}

static void gpt_header(unsigned char *header, uint64_t current, uint64_t backup,
                       uint64_t first, uint64_t last, uint64_t entries_lba,
                       const unsigned char disk_guid[16], uint32_t entries_crc) {
    memcpy(header, "EFI PART", 8);
    put_le32(header + 8, 0x00010000); put_le32(header + 12, 92);
    put_le64(header + 24, current); put_le64(header + 32, backup);
    put_le64(header + 40, first); put_le64(header + 48, last);
    memcpy(header + 56, disk_guid, 16);
    put_le64(header + 72, entries_lba);
    put_le32(header + 80, 128); put_le32(header + 84, 128); put_le32(header + 88, entries_crc);
    put_le32(header + 16, gpt_crc32(header, 92));
}

/* Partition metadata is written last, after the FAT volume, to avoid exposing a
 * partially populated installer to automounters. GPT's backup metadata belongs
 * at the actual end of the selected disk, not at the end of the staged volume. */
static void mbr_chs(unsigned char chs[3], uint64_t lba) {
    uint64_t cylinder = lba / (255 * 63);
    if (cylinder > 1023) { memset(chs, 0xff, 3); return; }
    chs[0] = (unsigned char)(lba / 63 % 255);
    chs[1] = (unsigned char)((lba % 63 + 1) | ((cylinder >> 2) & 0xc0));
    chs[2] = (unsigned char)cylinder;
}

static int windows_partition_layout(unsigned char *head, unsigned char *tail,
                                    uint64_t capacity, uint64_t volume_size, uint32_t sector,
                                    partition_scheme_t requested) {
    if ((sector != 512 && sector != 1024 && sector != 2048 && sector != 4096) ||
        capacity % sector || volume_size % sector || !volume_size || capacity < 2 * WINDOWS_ALIGNMENT ||
        volume_size > capacity - 2 * WINDOWS_ALIGNMENT) return -1;
    memset(head, 0, WINDOWS_ALIGNMENT); memset(tail, 0, WINDOWS_ALIGNMENT);
    uint64_t blocks = capacity / sector, start = WINDOWS_ALIGNMENT / sector, length = volume_size / sector;
    int gpt = requested != PARTscheme_MBR;
    unsigned char *mbr = head + 446;
    head[510] = 0x55; head[511] = 0xaa;
    if (!gpt) {
        if (start + length - 1 > UINT32_MAX) return -1;
        mbr[4] = 0xef; /* UEFI system partition on MBR, per UEFI 5.2.2. */
        mbr_chs(mbr + 1, start); mbr_chs(mbr + 5, start + length - 1);
        put_le32(mbr + 8, (uint32_t)start); put_le32(mbr + 12, (uint32_t)length);
        return 0;
    }
    mbr[1] = 0; mbr[2] = 2; mbr[3] = 0; mbr[4] = 0xee;
    mbr_chs(mbr + 5, blocks - 1);
    put_le32(mbr + 8, 1); put_le32(mbr + 12, blocks - 1 > UINT32_MAX ? UINT32_MAX : (uint32_t)(blocks - 1));
    size_t entries_bytes = 128 * 128;
    uint64_t entries_blocks = entries_bytes / sector;
    uint64_t first = 2 + entries_blocks, last = blocks - entries_blocks - 2;
    if (start < first || start + length - 1 > last) return -1;
    unsigned char *entries = head + 2 * sector;
    const unsigned char esp_guid[16] = {0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b};
    unsigned char disk_guid[16];
    memcpy(entries, esp_guid, sizeof(esp_guid));
    if (random_guid(disk_guid) || random_guid(entries + 16)) return -1;
    put_le64(entries + 32, start); put_le64(entries + 40, start + length - 1);
    const char *name = "Windows installer";
    for (size_t i = 0; name[i]; ++i) entries[56 + i * 2] = (unsigned char)name[i];
    uint32_t crc = gpt_crc32(entries, entries_bytes);
    memcpy(tail + WINDOWS_ALIGNMENT - sector - entries_bytes, entries, entries_bytes);
    gpt_header(head + sector, 1, blocks - 1, first, last, 2, disk_guid, crc);
    gpt_header(tail + WINDOWS_ALIGNMENT - sector, blocks - 1, 1, first, last,
               blocks - entries_blocks - 1, disk_guid, crc);
    return 0;
}

static int write_windows_region(int fd, uint64_t offset, const unsigned char *data,
                                 size_t size, size_t io_limit, write_context_t *ctx) {
    return lseek(fd, (off_t)offset, SEEK_SET) < 0 ? -1 : write_chunk_full(fd, data, size, io_limit, ctx);
}

static int verify_windows_region(int fd, uint64_t offset, const unsigned char *data,
                                  unsigned char *compare, size_t size, size_t io_limit, write_context_t *ctx) {
    if (!compare || lseek(fd, (off_t)offset, SEEK_SET) < 0 || read_chunk_full(fd, compare, size, io_limit, ctx, NULL) != (ssize_t)size ||
        memcmp(data, compare, size)) { errno = EIO; return -1; }
    return 0;
}

static int write_windows_media_fd(int dst, windows_volume_t *volume, uint64_t capacity,
                                  uint32_t sector, write_context_t *ctx) {
    size_t block = ctx->block_size / sector * sector;
    if (block < WINDOWS_ALIGNMENT) block = WINDOWS_ALIGNMENT;
    size_t alignment = sector > 4096 ? sector : 4096;
    unsigned char *buffer = NULL, *compare = NULL, *head = NULL, *tail = NULL;
    int changed = 0, result = -1;
    if (posix_memalign((void **)&buffer, alignment, block) ||
        posix_memalign((void **)&head, alignment, WINDOWS_ALIGNMENT) ||
        posix_memalign((void **)&tail, alignment, WINDOWS_ALIGNMENT) ||
        (ctx->verify && posix_memalign((void **)&compare, alignment, block))) {
        set_write_error(ctx, ENOMEM, "Cannot allocate Windows writer buffers"); goto done;
    }
    if (windows_partition_layout(head, tail, capacity, volume->size, sector, ctx->partition_scheme)) {
        set_write_error(ctx, EINVAL, "Cannot create a valid Windows partition table"); goto done;
    }
    struct stat source_stat;
    if (fstat(volume->fd, &source_stat) || !same_source(&volume->identity, &source_stat) ||
        !valid_windows_volume(volume->fd, volume->size, sector)) {
        set_write_error(ctx, EIO, "Windows staging data changed before writing"); goto done;
    }
    if (write_cancelled(ctx)) goto done;
    size_t write_limit = device_io_limit(dst, block, sector, 0);
    memset(buffer, 0, WINDOWS_ALIGNMENT);
    changed = 1;
    if (write_windows_region(dst, 0, buffer, WINDOWS_ALIGNMENT, write_limit, ctx) ||
        write_windows_region(dst, capacity - WINDOWS_ALIGNMENT, buffer, WINDOWS_ALIGNMENT, write_limit, ctx) ||
        lseek(dst, (off_t)WINDOWS_ALIGNMENT, SEEK_SET) < 0 || lseek(volume->fd, 0, SEEK_SET) < 0) {
        set_write_error(ctx, errno, "Cannot clear previous disk signatures"); goto done;
    }
    pthread_mutex_lock(&app.mutex);
    ctx->bytes_total = volume->size;
    pthread_mutex_unlock(&app.mutex);
    start_transfer_progress(ctx, STATE_WRITING);
    read_ahead_t reader;
    read_ahead_start(&reader, volume->fd, buffer, block, alignment, ctx);
    uint64_t written = 0;
    int transfer = transfer_chunks(&reader, dst, volume->size, sector, write_limit, NULL, volume->size, &written);
    read_ahead_stop(&reader);
    if (transfer || fstat(volume->fd, &source_stat) || !same_source(&volume->identity, &source_stat)) {
        set_write_error(ctx, transfer ? errno : EIO, "Windows installer write failed or staging data changed"); goto done;
    }
    if (write_cancelled(ctx)) goto done;
    set_write_status(ctx, STATE_SYNCING, 100, "Finalizing the Windows partition table…");
    if (write_windows_region(dst, capacity - WINDOWS_ALIGNMENT, tail, WINDOWS_ALIGNMENT, write_limit, ctx) ||
        write_windows_region(dst, 0, head, WINDOWS_ALIGNMENT, write_limit, ctx) || flush_disk(dst)) {
        set_write_error(ctx, errno, "Cannot finalize the Windows installer disk"); goto done;
    }
    changed = 0;
    if (ctx->verify && !write_cancelled(ctx)) {
#if defined(__linux__) && defined(BLKFLSBUF)
        (void)ioctl(dst, BLKFLSBUF);
#endif
        size_t read_limit = device_io_limit(dst, block, sector, 1);
        if (verify_windows_region(dst, 0, head, compare, WINDOWS_ALIGNMENT, read_limit, ctx) ||
            verify_windows_region(dst, capacity - WINDOWS_ALIGNMENT, tail, compare, WINDOWS_ALIGNMENT, read_limit, ctx) ||
            lseek(dst, (off_t)WINDOWS_ALIGNMENT, SEEK_SET) < 0 || lseek(volume->fd, 0, SEEK_SET) < 0) {
            set_write_error(ctx, EIO, "Windows partition verification failed"); goto done;
        }
        start_transfer_progress(ctx, STATE_VERIFYING);
        read_ahead_start(&reader, volume->fd, buffer, block, alignment, ctx);
        uint64_t verified;
        transfer = transfer_chunks(&reader, dst, volume->size, sector, read_limit, compare, volume->size, &verified);
        read_ahead_stop(&reader);
        if (transfer || fstat(volume->fd, &source_stat) || !same_source(&volume->identity, &source_stat)) {
            set_write_error(ctx, EIO, "Windows installer verification failed"); goto done;
        }
    }
    if (!write_cancelled(ctx)) result = 0;
done:
    if (changed) (void)flush_disk(dst);
    free(buffer); free(compare); free(head); free(tail);
    return result;
}

static int stream_windows_volume(int image_fd, windows_volume_t *volume, const device_t *target,
                                 write_context_t *ctx) {
    int dst = -1, result = -1;
    uint32_t sector = target->sector_size;
    struct stat source_stat;
    if (fstat(image_fd, &source_stat) || !same_source(&app.image.source_stat, &source_stat) ||
        source_is_on_target(volume->fd, target->path) || source_is_on_target(image_fd, target->path) ||
        target_is_unsafe(target->path)) {
        set_write_error(ctx, EACCES, "Source or target changed during Windows preparation"); goto done;
    }
    if (write_cancelled(ctx)) goto done;
    set_write_status(ctx, STATE_UNMOUNTING, 0, "Unmounting target drive…");
#if defined(__linux__)
    int unmounted = unmount_device_linux_deep(target->path);
#else
    int unmounted = unmount_device(target->path);
#endif
    if (unmounted) { set_write_error(ctx, EBUSY, "Could not safely unmount target"); goto done; }
    if (write_cancelled(ctx)) goto done;
    int flags = (ctx->verify ? O_RDWR : O_WRONLY) | O_CLOEXEC | O_NOFOLLOW;
#if defined(__linux__)
    flags |= O_EXCL;
#endif
    dst = open(target->path, flags);
    if (dst < 0) { set_write_error(ctx, errno, "Cannot open Windows target disk"); goto done; }
    if (!target_matches_fd(dst, target, sector) || target_is_unsafe(target->path)) {
        set_write_error(ctx, EACCES, "Target changed or became active"); goto done;
    }
    result = write_windows_media_fd(dst, volume, target->size, sector, ctx);
done:
    if (dst >= 0 && close(dst) && result == 0) {
        set_write_error(ctx, errno, "Cannot close the Windows installer disk");
        result = -1;
    }
    return result;
}

static int windows_usb_write(int image_fd, const device_t *target, write_context_t *ctx) {
    windows_volume_t volume;
    if (prepare_windows_volume(image_fd, target, ctx, &volume)) return -1;
    int result = stream_windows_volume(image_fd, &volume, target, ctx);
    close(volume.fd);
    if (!result) set_write_status(ctx, STATE_COMPLETE, 100, "Complete! Windows UEFI installer is ready.");
    return result;
}

void *write_thread(void *arg) {
    (void)arg;
    write_context_t *ctx = &app.ctx;
    const device_t *target = app.selected_device;
    const char *device_path = target->path;
    const char *image_path = app.image.path;
    int image_fd = -1, src_fd = -1, dst_fd = -1;
    pid_t src_pid = -1;
    const char *src_mode = "raw file";
    unsigned char *buffer = NULL, *compare = NULL;
    read_ahead_t reader = {0};
    uint64_t written = 0;
    int needs_flush = 0;

    set_write_status(ctx, STATE_PREPARING, 0, "Checking image and target...");
    if (write_cancelled(ctx)) goto cleanup;

    /* Device arrays are large enough to overflow a default macOS pthread stack. */
    device_t *available = calloc(MAX_DEVICES, sizeof(*available));
    if (!available) { set_write_error(ctx, ENOMEM, "Unable to check target"); goto cleanup; }
    int count = enumerate_devices(available, MAX_DEVICES);
    int present = 0;
    for (int i = 0; i < count; ++i) {
        if (same_device(target, &available[i]) && !available[i].readonly) {
            present = 1; break;
        }
    }
    free(available);
    if (!present) {
        set_write_error(ctx, ENODEV, "The selected whole disk changed or is no longer available");
        goto cleanup;
    }
    if (target_is_unsafe(device_path)) {
        set_write_error(ctx, EACCES, "Cannot safely prove the target is not a system disk");
        goto cleanup;
    }
    image_fd = open(image_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat source_stat;
    if (image_fd < 0 || fstat(image_fd, &source_stat) != 0 ||
        !same_source(&app.image.source_stat, &source_stat)) {
        set_write_error(ctx, EIO, "The source image changed after inspection");
        goto cleanup;
    }
    if (source_is_on_target(image_fd, device_path)) {
        set_write_error(ctx, EBUSY, "The source image may be stored on the target disk");
        goto cleanup;
    }
    if (write_cancelled(ctx)) goto cleanup;

    if (ctx->mode == WRITE_MODE_WINDOWS) {
        if (geteuid() != 0) set_write_error(ctx, EACCES, "Root privileges required for Windows mode");
        else if (windows_usb_write(image_fd, target, ctx) != 0 &&
                 ctx->state != STATE_ERROR && ctx->state != STATE_CANCELLED && !write_cancelled(ctx))
            set_write_error(ctx, EIO, "Windows installer creation failed");
        goto cleanup;
    }

    uint32_t sector = target->sector_size;
    if (sector < 512 || sector > 65536 || (sector & (sector - 1)) != 0 ||
        ctx->block_size < MIN_BLOCK_SIZE || ctx->block_size > MAX_BLOCK_SIZE) {
        set_write_error(ctx, EINVAL, "Unsupported I/O or sector size");
        goto cleanup;
    }
    size_t block_size = ctx->block_size / sector * sector;
    if (!block_size) block_size = sector;
    size_t alignment = sector > 4096 ? sector : 4096;
    if (posix_memalign((void **)&buffer, alignment, block_size) != 0 ||
        (ctx->verify && posix_memalign((void **)&compare, alignment, block_size) != 0)) {
        set_write_error(ctx, ENOMEM, "Cannot allocate aligned I/O buffers");
        goto cleanup;
    }
    uint64_t expected = app.image.compressed ? 0 : app.image.size;
    if (expected > target->size) {
        set_write_error(ctx, ENOSPC, "Image is larger than target");
        goto cleanup;
    }
    src_fd = open_image_reader(image_fd, app.image.type, &src_pid, &src_mode);
    if (src_fd < 0) {
        set_write_error(ctx, errno, "Cannot open image reader (check the decompressor)");
        goto cleanup;
    }
#if defined(POSIX_FADV_SEQUENTIAL)
    if (!app.image.compressed) (void)posix_fadvise(src_fd, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
#if defined(__APPLE__) && defined(F_RDAHEAD)
    if (!app.image.compressed) (void)fcntl(src_fd, F_RDAHEAD, 1);
#endif
    read_ahead_start(&reader, src_fd, buffer, block_size, alignment, ctx);
    unsigned char *first = NULL;
    ssize_t initial = read_ahead_next(&reader, &first);
    if (initial <= 0) {
        set_write_error(ctx, initial < 0 ? errno : EIO, "Image is unreadable or decompresses to an empty stream");
        goto cleanup;
    }
    if ((uint64_t)round_up_sector((size_t)initial, sector) > target->size) {
        set_write_error(ctx, ENOSPC, "Image exceeds target capacity");
        goto cleanup;
    }
    if (write_cancelled(ctx)) goto cleanup;

    set_write_status(ctx, STATE_UNMOUNTING, 0, "Unmounting target...");
#if defined(__linux__)
    int unmounted = unmount_device_linux_deep(device_path);
#else
    int unmounted = unmount_device(device_path);
#endif
    if (unmounted != 0) {
        set_write_error(ctx, EBUSY, "Could not safely unmount target");
        goto cleanup;
    }
    if (write_cancelled(ctx)) goto cleanup;

    int flags = (ctx->verify ? O_RDWR : O_WRONLY) | O_CLOEXEC | O_NOFOLLOW;
#if defined(__linux__)
    flags |= O_EXCL;
#endif
    dst_fd = open(device_path, flags);
    if (dst_fd < 0) {
        set_write_error(ctx, errno, "Cannot open target disk");
        goto cleanup;
    }
    if (!target_matches_fd(dst_fd, target, sector) || target_is_unsafe(device_path)) {
        set_write_error(ctx, EACCES, "Target changed or became active");
        goto cleanup;
    }

    start_transfer_progress(ctx, STATE_WRITING);
    needs_flush = 1;
    size_t write_limit = device_io_limit(dst_fd, block_size, sector, 0);
    if (transfer_chunks(&reader, dst_fd, target->size, sector, write_limit, NULL,
                        expected, &written) != 0) {
        set_write_error(ctx, errno, "Image write failed");
        goto cleanup;
    }
    read_ahead_stop(&reader);
    int close_result = close_image_reader(src_fd, src_pid, src_mode);
    src_fd = -1; src_pid = -1;
    if (close_result != 0) {
        set_write_error(ctx, EIO, "Image decompression failed");
        goto cleanup;
    }
    if (fstat(image_fd, &source_stat) != 0 || !same_source(&app.image.source_stat, &source_stat)) {
        set_write_error(ctx, EIO, "Source image changed during the write");
        goto cleanup;
    }
    pthread_mutex_lock(&app.mutex);
    ctx->bytes_total = written;
    ctx->speed = 0; ctx->eta = 0;
    pthread_mutex_unlock(&app.mutex);
    set_write_status(ctx, STATE_SYNCING, 100.0, "Flushing data to the device...");
    if (flush_disk(dst_fd) != 0) {
        set_write_error(ctx, errno, "Final device flush failed");
        goto cleanup;
    }
    needs_flush = 0;
    if (write_cancelled(ctx)) goto cleanup;

    if (ctx->verify) {
        /* Keep the same device descriptor/exclusive handle, avoiding a remount
         * or device-path reuse between writing and verification. */
#if defined(POSIX_FADV_DONTNEED)
        (void)posix_fadvise(dst_fd, 0, 0, POSIX_FADV_DONTNEED);
#endif
#if defined(__linux__) && defined(BLKFLSBUF)
        /* Invalidate the cache of the exclusively opened, flushed target so
         * read-back verification prefers actual device reads. */
        (void)ioctl(dst_fd, BLKFLSBUF);
#endif
        if (lseek(dst_fd, 0, SEEK_SET) < 0) {
            set_write_error(ctx, errno, "Cannot seek target for verification");
            goto cleanup;
        }
        src_fd = open_image_reader(image_fd, app.image.type, &src_pid, &src_mode);
        if (src_fd < 0) {
            set_write_error(ctx, errno, "Cannot reopen source stream for verification");
            goto cleanup;
        }
        start_transfer_progress(ctx, STATE_VERIFYING);
        read_ahead_start(&reader, src_fd, buffer, block_size, alignment, ctx);
        uint64_t verified;
        size_t read_limit = device_io_limit(dst_fd, block_size, sector, 1);
        if (transfer_chunks(&reader, dst_fd, target->size, sector, read_limit, compare,
                            written, &verified) != 0) {
            set_write_error(ctx, errno, "Verification failed");
            goto cleanup;
        }
        read_ahead_stop(&reader);
        close_result = close_image_reader(src_fd, src_pid, src_mode);
        src_fd = -1; src_pid = -1;
        if (close_result != 0 || fstat(image_fd, &source_stat) != 0 ||
            !same_source(&app.image.source_stat, &source_stat)) {
            set_write_error(ctx, EIO, "Source stream changed or failed during verification");
            goto cleanup;
        }
    }
    if (write_cancelled(ctx)) goto cleanup;
    if (close(dst_fd) != 0) {
        dst_fd = -1;
        set_write_error(ctx, errno, "Cannot close target disk");
        goto cleanup;
    }
    dst_fd = -1;
    set_write_status(ctx, STATE_COMPLETE, 100.0, "Complete!");

cleanup:
    read_ahead_stop(&reader);
    abort_image_reader(src_fd, src_pid);
    int cancelled = write_cancelled(ctx) || ctx->state == STATE_CANCELLED;
    if (dst_fd >= 0) {
        if (needs_flush) {
            if (cancelled) set_write_status(ctx, STATE_SYNCING, -1, "Stopping and flushing partial write...");
            if (flush_disk(dst_fd) != 0)
                log_message("ERROR", "Flush after incomplete write failed: %s", strerror(errno));
        }
        close(dst_fd);
    }
    if (image_fd >= 0) close(image_fd);
    free(compare);
    free(buffer);
    if (cancelled && ctx->state != STATE_COMPLETE)
        set_write_status(ctx, STATE_CANCELLED, -1, "Cancelled by user");
    write_status_snapshot_throttled(ctx, 1);
    pthread_mutex_lock(&app.mutex);
    app.running = 0;
    pthread_mutex_unlock(&app.mutex);
    return NULL;
}

void signal_handler(int sig) {
    signal_received = sig;
}

#ifndef CLI_MODE

typedef struct {
    uint64_t generation;
    int count;
    device_t devices[MAX_DEVICES];
} device_probe_t;

typedef struct {
    uint64_t generation;
    char path[MAX_PATH_LEN];
    image_info_t image;
    char error[512];
} image_probe_t;

static int gui_windows_mode(void) {
    return windows_mode_supported() && app.bootable_check &&
           gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app.bootable_check));
}

static int selection_ready(void) {
    const device_t *target = app.selected_device;
    if (!disk_writes_supported() || app.image_probing || app.devices_probing ||
        app.image_error[0] || !app.image.path[0] || !writable_image_type(app.image.type) ||
        !target || target->readonly || !target->sector_size || !target->size) return 0;
    return app.image.compressed || gui_windows_mode() || app.image.size <= target->size;
}

static void update_write_enabled(void) {
    int enabled = !app.running && !app.timer_id && !app.chooser_open;
    gtk_widget_set_sensitive(app.browse_button, enabled);
    gtk_widget_set_sensitive(app.image_entry, enabled);
    gtk_widget_set_sensitive(app.refresh_button, enabled && !app.devices_probing);
    gtk_widget_set_sensitive(app.device_list, enabled && !app.devices_probing);
    gtk_widget_set_sensitive(app.verify_check, enabled);
    gtk_widget_set_sensitive(app.sync_check, enabled);
    gtk_widget_set_sensitive(app.blocksize_combo, enabled);
    gtk_widget_set_sensitive(app.bootable_check, enabled && windows_mode_supported() &&
                             !app.image_probing && app.image.type == IMG_ISO && !app.image_error[0]);
    gtk_widget_set_sensitive(app.partition_combo, enabled && gui_windows_mode());
    gtk_widget_set_sensitive(app.write_button, enabled && selection_ready());
}

static void update_ready_status(void) {
    if (app.running || app.timer_id) return;
    const char *message = "Ready to write";
    char ready[512];
    if (app.image_probing) message = "Inspecting image...";
    else if (app.image_error[0]) message = app.image_error;
    else if (app.devices_probing) message = "Scanning devices...";
    else if (!disk_writes_supported()) message = "Disk writing is unavailable on this operating system";
    else if (app.device_scan_failed) message = "Device scan failed. Try refreshing the device list.";
    else if (!app.device_count) message = "Connect a target drive and click Refresh Devices";
    else if (!app.image.path[0]) message = "Choose a disk image";
    else if (!app.selected_device) message = "Select a target disk";
    else if (app.selected_device->readonly) message = "This drive is read-only";
    else if (!app.selected_device->sector_size) message = "Cannot determine this drive's sector size";
    else if (!app.image.compressed && !gui_windows_mode() && app.image.size > app.selected_device->size)
        message = "The selected image is larger than the target";
    else if (app.image.is_windows && !gui_windows_mode()) message = "Windows ISO selected (raw copy may not boot)";
    else {
        char size[32];
        format_size(app.image.size, size, sizeof(size));
        snprintf(ready, sizeof(ready), "%s · %s · Ready to write",
                 gui_windows_mode() ? "Windows UEFI installer" : get_image_type_name(app.image.type), size);
        message = ready;
    }
    gtk_label_set_text(GTK_LABEL(app.status_label), message);
    gtk_widget_set_tooltip_text(app.status_label, message);
    update_write_enabled();
}

static void device_probe_worker(GTask *task, gpointer source_object,
                                gpointer task_data, GCancellable *cancellable) {
    (void)source_object; (void)cancellable;
    device_probe_t *probe = task_data;
    probe->count = enumerate_devices(probe->devices, MAX_DEVICES);
    g_task_return_boolean(task, TRUE);
}

static void device_probe_finished(GObject *source, GAsyncResult *result,
                                  gpointer user_data) {
    (void)source; (void)user_data;
    GTask *task = G_TASK(result);
    device_probe_t *probe = g_task_get_task_data(task);
    if (!app.window || probe->generation != app.device_probe_generation) return;
    app.devices_probing = 0;
    if (app.running) { update_write_enabled(); return; }
    device_t previous = {0};
    if (app.selected_device) previous = *app.selected_device;
    app.selected_device = NULL;
    gtk_list_store_clear(app.device_store);
    app.device_scan_failed = probe->count < 0;
    app.device_count = probe->count > 0 ? probe->count : 0;
    if (app.device_count > MAX_DEVICES) app.device_count = MAX_DEVICES;
    memcpy(app.devices, probe->devices, sizeof(device_t) * (size_t)app.device_count);
    GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(app.device_list));
    for (int i = 0; i < app.device_count; ++i) {
        device_t *dev = &app.devices[i];
        char size[32], model[512], details[256];
        format_size(dev->size, size, sizeof(size));
        snprintf(model, sizeof(model), "%s%s", dev->model[0] ? dev->model : "Disk",
                 dev->readonly ? " · Read-only" : "");
        snprintf(details, sizeof(details), "%s%s%s", dev->removability_reason,
                 dev->bus[0] ? " · " : "", dev->bus);
        gchar *tooltip = g_markup_escape_text(details, -1);
        GtkTreeIter iter;
        gtk_list_store_append(app.device_store, &iter);
        gtk_list_store_set(app.device_store, &iter, 0, dev->path, 1, i, 2, size, 3, model,
                           4, removability_name(dev->removability), 5, tooltip, -1);
        g_free(tooltip);
        if (previous.path[0] && same_device(&previous, dev)) gtk_tree_selection_select_iter(selection, &iter);
    }
    update_ready_status();
}

void update_device_list(void) {
    if (app.running || app.devices_probing) return;
    device_probe_t *probe = g_try_new0(device_probe_t, 1);
    if (!probe) {
        gtk_label_set_text(GTK_LABEL(app.status_label), "Cannot allocate device scan");
        return;
    }
    probe->generation = ++app.device_probe_generation;
    app.devices_probing = 1;
    update_ready_status();
    GTask *task = g_task_new(NULL, NULL, device_probe_finished, NULL);
    g_task_set_task_data(task, probe, g_free);
    g_task_run_in_thread(task, device_probe_worker);
    g_object_unref(task);
}

static int image_probe_cancelled(void *data) {
    return g_cancellable_is_cancelled(G_CANCELLABLE(data));
}

static void image_probe_worker(GTask *task, gpointer source_object,
                               gpointer task_data, GCancellable *cancellable) {
    (void)source_object;
    image_probe_t *probe = task_data;
    int result = inspect_image(probe->path, -1, &probe->image, image_probe_cancelled,
                               cancellable, probe->error, sizeof(probe->error));
    g_task_return_boolean(task, result == 0);
}

static void image_probe_finished(GObject *source, GAsyncResult *result,
                                 gpointer user_data) {
    (void)source; (void)user_data;
    GTask *task = G_TASK(result);
    image_probe_t *probe = g_task_get_task_data(task);
    gboolean ok = g_task_propagate_boolean(task, NULL);
    if (!app.window || probe->generation != app.image_probe_generation) return;
    g_clear_object(&app.image_cancellable);
    app.image_probing = 0;
    if (ok) {
        app.image = probe->image;
        app.image_error[0] = '\0';
    } else {
        memset(&app.image, 0, sizeof(app.image));
        snprintf(app.image_error, sizeof(app.image_error), "%s",
                 probe->error[0] ? probe->error : "Could not inspect image");
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app.bootable_check),
                                 ok && app.image.is_windows && windows_mode_supported());
    update_ready_status();
}

static void invalidate_image(void) {
    ++app.image_probe_generation;
    if (app.image_cancellable) g_cancellable_cancel(app.image_cancellable);
    g_clear_object(&app.image_cancellable);
    app.image_probing = 0;
    memset(&app.image, 0, sizeof(app.image));
    app.image_error[0] = '\0';
    if (app.bootable_check) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app.bootable_check), FALSE);
}

static void queue_image_probe(const char *filename) {
    if (app.running) return;
    invalidate_image();
    if (!filename || !*filename || strlen(filename) >= MAX_PATH_LEN) {
        snprintf(app.image_error, sizeof(app.image_error), "Invalid image file path");
        update_ready_status();
        return;
    }
    gchar *display = g_filename_display_name(filename);
    app.setting_image_entry = 1;
    gtk_entry_set_text(GTK_ENTRY(app.image_entry), display);
    app.setting_image_entry = 0;
    g_free(display);
    image_probe_t *probe = g_try_new0(image_probe_t, 1);
    if (!probe) {
        snprintf(app.image_error, sizeof(app.image_error), "Cannot allocate image inspection");
        update_ready_status();
        return;
    }
    probe->generation = app.image_probe_generation;
    snprintf(probe->path, sizeof(probe->path), "%s", filename);
    app.image_cancellable = g_cancellable_new();
    app.image_probing = 1;
    update_ready_status();
    GTask *task = g_task_new(NULL, app.image_cancellable, image_probe_finished, NULL);
    g_task_set_task_data(task, probe, g_free);
    g_task_run_in_thread(task, image_probe_worker);
    g_object_unref(task);
}

static void on_image_entry_changed(GtkEditable *editable, gpointer data) {
    (void)editable; (void)data;
    if (app.setting_image_entry || app.running) return;
    invalidate_image();
    snprintf(app.image_error, sizeof(app.image_error), "Press Enter to inspect the image path");
    update_ready_status();
}

static void on_image_entry_activate(GtkEntry *entry, gpointer data) {
    (void)data;
    gchar *filename = g_filename_from_utf8(gtk_entry_get_text(entry), -1, NULL, NULL, NULL);
    queue_image_probe(filename);
    g_free(filename);
}

static void on_image_dropped(GtkWidget *widget, GdkDragContext *context, gint x, gint y,
                             GtkSelectionData *selection, guint info, guint timestamp, gpointer data) {
    (void)widget; (void)x; (void)y; (void)info; (void)data;
    gchar **uris = gtk_selection_data_get_uris(selection);
    gchar *filename = uris && uris[0] && !uris[1] ? g_filename_from_uri(uris[0], NULL, NULL) : NULL;
    gboolean accepted = filename && !app.running && !app.timer_id && !app.chooser_open;
    if (accepted) queue_image_probe(filename);
    gtk_drag_finish(context, accepted, FALSE, timestamp);
    g_free(filename);
    g_strfreev(uris);
}

static void configure_image_chooser(GtkFileChooser *chooser) {
    gtk_file_chooser_set_local_only(chooser, TRUE);
    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Disk images and compressed images");
    const char *patterns[] = {"*.iso", "*.ISO", "*.img", "*.IMG", "*.raw", "*.RAW",
                              "*.xz", "*.XZ", "*.gz", "*.GZ", "*.bz2", "*.BZ2",
                              "*.zst", "*.ZST", "*.lz4", "*.LZ4", NULL};
    for (int i = 0; patterns[i]; ++i) gtk_file_filter_add_pattern(filter, patterns[i]);
    gtk_file_chooser_add_filter(chooser, filter);
    GtkFileFilter *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(chooser, all);
}

static void image_chooser_closed(char *filename) {
    app.chooser_open = 0;
    if (filename) queue_image_probe(filename);
    else update_ready_status();
    g_free(filename);
}

#if GTK_CHECK_VERSION(3, 20, 0)
static void on_native_chooser_response(GtkNativeDialog *dialog, gint response, gpointer data) {
    (void)data;
    char *filename = response == GTK_RESPONSE_ACCEPT ?
                     gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog)) : NULL;
    gtk_native_dialog_destroy(dialog);
    g_object_unref(dialog);
    image_chooser_closed(filename);
}
#else
static void on_chooser_response(GtkDialog *dialog, gint response, gpointer data) {
    (void)data;
    char *filename = response == GTK_RESPONSE_ACCEPT ?
                     gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog)) : NULL;
    gtk_widget_destroy(GTK_WIDGET(dialog));
    image_chooser_closed(filename);
}
#endif

void on_browse_clicked(GtkButton *button, gpointer user_data) {
    (void)button; (void)user_data;
    if (app.running || app.chooser_open) return;
    app.chooser_open = 1;
    update_write_enabled();
#if GTK_CHECK_VERSION(3, 20, 0)
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new(
        "Select Disk Image", GTK_WINDOW(app.window), GTK_FILE_CHOOSER_ACTION_OPEN, NULL, NULL);
    configure_image_chooser(GTK_FILE_CHOOSER(dialog));
    gtk_native_dialog_set_modal(GTK_NATIVE_DIALOG(dialog), TRUE);
    g_signal_connect(dialog, "response", G_CALLBACK(on_native_chooser_response), NULL);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(dialog));
#else
    GtkWidget *dialog = gtk_file_chooser_dialog_new(
        "Select Disk Image", GTK_WINDOW(app.window), GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, NULL);
    configure_image_chooser(GTK_FILE_CHOOSER(dialog));
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    g_signal_connect(dialog, "response", G_CALLBACK(on_chooser_response), NULL);
    gtk_widget_show(dialog);
#endif
}

void on_refresh_clicked(GtkButton *button, gpointer user_data) {
    (void)button; (void)user_data;
    update_device_list();
}

void on_device_selected(GtkTreeSelection *selection, gpointer user_data) {
    (void)user_data;
    GtkTreeModel *model;
    GtkTreeIter iter;
    app.selected_device = NULL;
    if (gtk_tree_selection_get_selected(selection, &model, &iter)) {
        int index;
        gtk_tree_model_get(model, &iter, 1, &index, -1);
        if (index >= 0 && index < app.device_count) app.selected_device = &app.devices[index];
    }
    update_ready_status();
}

static void on_windows_mode_toggled(GtkToggleButton *button, gpointer user_data) {
    (void)button; (void)user_data;
    update_ready_status();
}

/* Use the desktop's GTK theme and only bridge its color-scheme preference.
 * AppKit is already loaded by GDK Quartz; resolving its C runtime keeps the
 * documented single-file C build working without an Objective-C compiler. */
static void apply_color_scheme(guint32 scheme) {
    GtkSettings *settings = gtk_settings_get_default();
    if (!settings || g_getenv("GTK_THEME")) return;
    if (scheme == 1 || scheme == 2) {
        gboolean current = FALSE;
        g_object_get(settings, "gtk-application-prefer-dark-theme", &current, NULL);
        if (current != (scheme == 1))
            g_object_set(settings, "gtk-application-prefer-dark-theme", scheme == 1, NULL);
    } else {
#if GTK_CHECK_VERSION(3, 20, 0)
        gtk_settings_reset_property(settings, "gtk-application-prefer-dark-theme");
#endif
    }
}

#if defined(__APPLE__) && defined(GDK_WINDOWING_QUARTZ)
static int macos_appearance_is_dark(void) {
    typedef void *(*lookup_t)(const char *);
    typedef void *(*send_t)(void *, void *);
    typedef unsigned char (*responds_t)(void *, void *, void *);
    lookup_t get_class = (lookup_t)dlsym(RTLD_DEFAULT, "objc_getClass");
    lookup_t selector = (lookup_t)dlsym(RTLD_DEFAULT, "sel_registerName");
    send_t send = (send_t)dlsym(RTLD_DEFAULT, "objc_msgSend");
    responds_t responds = (responds_t)dlsym(RTLD_DEFAULT, "objc_msgSend");
    if (!get_class || !selector || !send) return -1;
    void *application_class = get_class("NSApplication");
    void *application = application_class ? send(application_class, selector("sharedApplication")) : NULL;
    void *effective = selector("effectiveAppearance");
    if (!application || !responds(application, selector("respondsToSelector:"), effective)) return -1;
    void *appearance = send(application, effective);
    void *name = appearance ? send(appearance, selector("name")) : NULL;
    const char *utf8 = name ? (const char *)send(name, selector("UTF8String")) : NULL;
    return utf8 ? strstr(utf8, "Dark") != NULL : -1;
}

static gboolean refresh_macos_appearance(gpointer unused) {
    (void)unused;
    int dark = macos_appearance_is_dark();
    if (dark >= 0) apply_color_scheme(dark ? 1 : 2);
    return G_SOURCE_CONTINUE;
}
#else
static void desktop_theme_changed(GSettings *settings, gchar *key, gpointer unused) {
    (void)key; (void)unused;
    gchar *scheme = g_settings_get_string(settings, "color-scheme");
    apply_color_scheme(!strcmp(scheme, "prefer-dark") ? 1 : !strcmp(scheme, "prefer-light") ? 2 : 0);
    g_free(scheme);
}

static void configure_gnome_theme_fallback(void) {
    const char *desktop = g_getenv("XDG_CURRENT_DESKTOP");
    if (!desktop || !strstr(desktop, "GNOME")) return;
    GSettingsSchemaSource *source = g_settings_schema_source_get_default();
    GSettingsSchema *schema = source ? g_settings_schema_source_lookup(source, "org.gnome.desktop.interface", TRUE) : NULL;
    if (!schema) return;
    if (g_settings_schema_has_key(schema, "color-scheme")) {
        GSettings *settings = g_settings_new_full(schema, NULL, NULL);
        desktop_theme_changed(settings, NULL, NULL);
        g_signal_connect(settings, "changed::color-scheme", G_CALLBACK(desktop_theme_changed), NULL);
    }
    g_settings_schema_unref(schema);
}

static void apply_portal_value(GVariant *value) {
    if (!value) return;
    while (g_variant_is_of_type(value, G_VARIANT_TYPE_VARIANT)) {
        GVariant *nested = g_variant_get_variant(value);
        g_variant_unref(value);
        value = nested;
    }
    if (g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32))
        apply_color_scheme(g_variant_get_uint32(value));
    g_variant_unref(value);
}

static void portal_theme_changed(GDBusProxy *proxy, gchar *sender, gchar *signal_name,
                                 GVariant *parameters, gpointer unused) {
    (void)proxy; (void)sender; (void)unused;
    if (strcmp(signal_name, "SettingChanged") ||
        !g_variant_is_of_type(parameters, G_VARIANT_TYPE("(ssv)"))) return;
    const gchar *space, *key;
    GVariant *value;
    g_variant_get(parameters, "(&s&sv)", &space, &key, &value);
    if (!strcmp(space, "org.freedesktop.appearance") && !strcmp(key, "color-scheme"))
        apply_portal_value(value);
    else g_variant_unref(value);
}

static void portal_theme_read(GObject *source, GAsyncResult *result, gpointer unused) {
    (void)unused;
    GVariant *reply = g_dbus_proxy_call_finish(G_DBUS_PROXY(source), result, NULL);
    if (!reply) { configure_gnome_theme_fallback(); return; }
    if (g_variant_is_of_type(reply, G_VARIANT_TYPE("(v)"))) {
        GVariant *value;
        g_variant_get(reply, "(v)", &value);
        apply_portal_value(value);
    }
    g_variant_unref(reply);
}

static void portal_theme_ready(GObject *source, GAsyncResult *result, gpointer unused) {
    (void)source; (void)unused;
    GDBusProxy *proxy = g_dbus_proxy_new_for_bus_finish(result, NULL);
    if (!proxy) { configure_gnome_theme_fallback(); return; }
    /* The proxy lives for the GUI's process lifetime and delivers live changes. */
    g_signal_connect(proxy, "g-signal", G_CALLBACK(portal_theme_changed), NULL);
    g_dbus_proxy_call(proxy, "Read", g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"),
                      G_DBUS_CALL_FLAGS_NONE, 3000, NULL, portal_theme_read, NULL);
}
#endif

static void configure_gui_appearance(void) {
    if (g_getenv("GTK_THEME")) return;
#if defined(__APPLE__) && defined(GDK_WINDOWING_QUARTZ)
    g_object_set(gtk_settings_get_default(), "gtk-dialogs-use-header", FALSE, NULL);
    refresh_macos_appearance(NULL);
    g_timeout_add_seconds(1, refresh_macos_appearance, NULL);
#else
    /* XSettings and GTK configuration remain authoritative on desktops without
     * the appearance portal. Portal calls never block the UI thread. */
    g_dbus_proxy_new_for_bus(G_BUS_TYPE_SESSION, G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES,
                             NULL, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                             "org.freedesktop.portal.Settings", NULL, portal_theme_ready, NULL);
#endif
}

gboolean update_progress(gpointer user_data) {
    (void)user_data;
    double progress, speed;
    time_t eta;
    uint64_t total;
    int running;
    write_state_t state;
    char message[512];
    pthread_mutex_lock(&app.mutex);
    progress = app.ctx.progress;
    speed = app.ctx.speed;
    eta = app.ctx.eta;
    total = app.ctx.bytes_total;
    state = app.ctx.state;
    snprintf(message, sizeof(message), "%s", app.ctx.message);
    running = app.running;
    pthread_mutex_unlock(&app.mutex);
    if (progress < 0.0) progress = 0.0;
    if (progress > 100.0) progress = 100.0;
    char percent[64];
    if ((state == STATE_WRITING && total == 0) || state == STATE_PREPARING || state == STATE_UNMOUNTING) {
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(app.progress_bar));
        snprintf(percent, sizeof(percent), "%s", state == STATE_WRITING ? "Streaming" : "Preparing");
    } else {
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app.progress_bar), progress / 100.0);
        snprintf(percent, sizeof(percent), "%.1f%%", progress);
    }
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), percent);
    gtk_label_set_text(GTK_LABEL(app.status_label), message);
    char speed_str[64];
    format_speed(speed, speed_str, sizeof(speed_str));
    gtk_label_set_text(GTK_LABEL(app.speed_label), speed > 0.0 ? speed_str : "--");
    char eta_str[64];
    format_time(eta, eta_str, sizeof(eta_str));
    gtk_label_set_text(GTK_LABEL(app.eta_label), eta > 0 ? eta_str : "--");

    if (!running) {
        app.timer_id = 0;
        update_write_enabled();
        gtk_widget_set_sensitive(app.cancel_button, FALSE);
        if (state == STATE_COMPLETE || state == STATE_ERROR) {
            GtkWidget *dialog = gtk_message_dialog_new(
                GTK_WINDOW(app.window), GTK_DIALOG_MODAL,
                state == STATE_COMPLETE ? GTK_MESSAGE_INFO : GTK_MESSAGE_ERROR,
                GTK_BUTTONS_OK, "%s", state == STATE_COMPLETE ?
                "Image written successfully!" : message);
            gtk_dialog_run(GTK_DIALOG(dialog));
            gtk_widget_destroy(dialog);
        }
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

/* This dialog is launched by sudo -A; stdout belongs only to sudo. */
static int prompt_password(const char *prompt) {
    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        "UnixImage — Administrator authentication", NULL, GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Authenticate", GTK_RESPONSE_OK, NULL);
#if GTK_CHECK_VERSION(3, 22, 0)
    GdkDisplay *display = gdk_display_get_default();
    if (display && gdk_display_get_n_monitors(display) > 0)
#endif
        gtk_window_set_position(GTK_WINDOW(dialog), GTK_WIN_POS_CENTER);
    gtk_window_set_keep_above(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 380, -1);
    gtk_window_set_resizable(GTK_WINDOW(dialog), FALSE);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(content), 12);
    GtkWidget *label = gtk_label_new(prompt);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 42);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_box_pack_start(GTK_BOX(content), label, FALSE, FALSE, 6);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
    gtk_entry_set_input_purpose(GTK_ENTRY(entry), GTK_INPUT_PURPOSE_PASSWORD);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_box_pack_start(GTK_BOX(content), entry, FALSE, FALSE, 6);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    gtk_widget_show_all(dialog);
    gtk_widget_grab_focus(entry);
    gtk_window_present(GTK_WINDOW(dialog));
    int result = 1;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) {
        const char *password = gtk_entry_get_text(GTK_ENTRY(entry));
        if (printf("%s\n", password) >= 0 && fflush(stdout) == 0) result = 0;
    }
    gtk_entry_set_text(GTK_ENTRY(entry), "");
    gtk_widget_destroy(dialog);
    return result;
}

static int sudo_askpass(int argc, char **argv) {
    gtk_disable_setlocale();
    if (!gtk_init_check(NULL, NULL)) {
        fprintf(stderr, "Cannot open the display for the sudo password prompt.\n");
        return 1;
    }
    configure_gui_appearance();
    return prompt_password(argc > 2 ? argv[2] : "Administrator password:");
}

static gboolean privileged_status_poll(gpointer user_data) {
    privileged_write_job_t *job = user_data;
    struct flock lock = {0};
    lock.l_type = F_RDLCK;
    lock.l_whence = SEEK_SET;
    lock.l_len = STATUS_CANCEL_OFFSET;
    if (fcntl(job->status_descriptor, F_SETLK, &lock) != 0) return G_SOURCE_CONTINUE;
    char record[1200];
    ssize_t n = pread(job->status_descriptor, record, sizeof(record) - 1, 0);
    lock.l_type = F_UNLCK;
    (void)fcntl(job->status_descriptor, F_SETLK, &lock);
    if (n <= 0) {
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(app.progress_bar));
        return G_SOURCE_CONTINUE;
    }
    record[n] = '\0';
    double progress = 0, speed = 0;
    unsigned long long bytes_written = 0, bytes_total = 0;
    long eta = 0;
    int state = 0, message_start = 0;
    if (sscanf(record, "%lf\n%llu\n%llu\n%lf\n%ld\n%d\n%n",
               &progress, &bytes_written, &bytes_total, &speed, &eta, &state, &message_start) != 6 ||
        state < STATE_IDLE || state > STATE_CANCELLED) return G_SOURCE_CONTINUE;
    job->status_seen = 1;
    job->final_state = state;
    char *message = record + message_start;
    message[strcspn(message, "\r\n")] = '\0';
    if (job->cancel_requested && state != STATE_COMPLETE && state != STATE_CANCELLED && state != STATE_ERROR)
        message = "Cancellation requested; waiting for writer...";
    gtk_label_set_text(GTK_LABEL(app.status_label), message);
    if ((state == STATE_WRITING && !bytes_total) || state == STATE_PREPARING || state == STATE_UNMOUNTING) {
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(app.progress_bar));
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar),
                                  state == STATE_WRITING ? "Streaming" : "Preparing");
    } else {
        double fraction = progress >= 0 && progress <= 100 ? progress / 100.0 : 0.0;
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app.progress_bar), fraction);
        char percent[64];
        snprintf(percent, sizeof(percent), "%.1f%%", fraction * 100);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), percent);
    }
    char speed_text[32], eta_text[32];
    format_speed(speed, speed_text, sizeof(speed_text));
    format_time((time_t)eta, eta_text, sizeof(eta_text));
    gtk_label_set_text(GTK_LABEL(app.speed_label), speed > 0 ? speed_text : "—");
    gtk_label_set_text(GTK_LABEL(app.eta_label), eta > 0 ? eta_text : "—");
    return G_SOURCE_CONTINUE;
}

static const char *gui_privilege_tool(void) {
    char path[PATH_MAX];
    /* The GTK askpass prompt works on Quartz, Wayland and X11 without depending
     * on a running polkit agent. Keep pkexec as a Linux fallback. */
    if (trusted_command("sudo", path, sizeof(path)) == 0) return "sudo";
#if defined(__linux__)
    if (trusted_command("pkexec", path, sizeof(path)) == 0) return "pkexec";
#endif
    if (trusted_command("doas", path, sizeof(path)) == 0) return "doas";
    return NULL;
}

/* Prefer the matching standalone writer. This keeps GTK and its user-owned
 * runtime libraries out of the elevated process when installed together. */
static const char *privileged_writer_path(char sibling[PATH_MAX]) {
    const char *slash = strrchr(app_exe_path, '/');
    if (!slash) return app_exe_path;
    int len = snprintf(sibling, PATH_MAX, "%.*s/uniximage-cli", (int)(slash - app_exe_path), app_exe_path);
    if (len <= 0 || len >= PATH_MAX || access(sibling, X_OK) != 0) return app_exe_path;
    struct stat st;
    if (stat(sibling, &st) != 0 || !S_ISREG(st.st_mode)) return app_exe_path;
    int pipefd[2];
    if (make_pipe(pipefd)) return app_exe_path;
    const char *args[] = {sibling, "--version", NULL};
    pid_t pid;
    if (spawn_redirected(sibling, args, trusted_env, -1, pipefd[1], -1, &pid)) {
        close(pipefd[0]); close(pipefd[1]); return app_exe_path;
    }
    close(pipefd[1]);
    char version[128] = "";
    struct pollfd ready = {pipefd[0], POLLIN, 0};
    int rc = poll(&ready, 1, 1500);
    ssize_t count = rc > 0 ? read(pipefd[0], version, sizeof(version) - 1) : -1;
    close(pipefd[0]);
    if (count < 0) (void)kill(pid, SIGKILL);
    int status;
    pid_t waited;
    do { waited = waitpid(pid, &status, WNOHANG); } while (waited < 0 && errno == EINTR);
    if (waited == 0) {
        /* The version command is normally complete when its output arrives. */
        for (int i = 0; i < 20 && waited == 0; ++i) {
            struct timespec pause = {0, 10000000L}; nanosleep(&pause, NULL);
            waited = waitpid(pid, &status, WNOHANG);
        }
        if (waited == 0) { (void)kill(pid, SIGKILL); do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR); }
    }
    if (waited != pid || !WIFEXITED(status) || WEXITSTATUS(status) || count <= 0) return app_exe_path;
    version[strcspn(version, "\r\n")] = '\0';
    return !strcmp(version, "UnixImage v" VERSION) ? sibling : app_exe_path;
}

static int launch_privileged_cli_write(privileged_write_job_t *job, const char *tool_path, int use_sudo) {
    char block_size_arg[32];
    if (!app_exe_path[0]) {
        snprintf(job->last_output, sizeof(job->last_output), "Cannot resolve the UnixImage executable path");
        return -1;
    }
    int result = -1;
    gchar *helper_dir = NULL, *helper_path = NULL;
    gchar **env = g_get_environ();
    const char *unsafe_env[] = {
        "LD_PRELOAD", "LD_LIBRARY_PATH", "LD_AUDIT", "DYLD_INSERT_LIBRARIES",
        "DYLD_LIBRARY_PATH", "BASH_ENV", "ENV", "PYTHONPATH", "PYTHONHOME", NULL
    };
    /* g_environ_unsetenv() takes ownership of env and returns the same
     * allocation after removing entries.  DO NOT g_strfreev(env) inside
     * this loop: that frees the array still needed on the next iteration
     * (the v2.4.0 crash observed in run_privileged_cli_write).
     * Release the final array exactly once at the cleanup label. */
    for (int i = 0; unsafe_env[i]; i++) {
        env = g_environ_unsetenv(env, unsafe_env[i]);
    }
    if (use_sudo) {
        /* A private helper handles arbitrary sudo/PAM prompts, with no password
         * in argv, the environment, a file, or the writer's captured output. */
        GError *error = NULL;
        helper_dir = g_dir_make_tmp("uniximage-askpass-XXXXXX", &error);
        if (!helper_dir) {
            snprintf(job->last_output, sizeof(job->last_output), "%s", error->message);
            g_clear_error(&error);
            goto cleanup;
        }
        helper_path = g_build_filename(helper_dir, "askpass", NULL);
        gchar *quoted_exe = g_shell_quote(app_exe_path);
        gchar *script = g_strdup_printf("#!/bin/sh\nexec %s --sudo-askpass \"$@\"\n", quoted_exe);
        g_free(quoted_exe);
        gboolean written = g_file_set_contents(helper_path, script, -1, &error);
        g_free(script);
        if (!written || chmod(helper_path, 0700) != 0) {
            snprintf(job->last_output, sizeof(job->last_output), "Cannot create sudo helper: %s",
                     error ? error->message : strerror(errno));
            g_clear_error(&error);
            goto cleanup;
        }
        env = g_environ_setenv(env, "SUDO_ASKPASS", helper_path, TRUE);
    }

    snprintf(block_size_arg, sizeof(block_size_arg), "%lu", (unsigned long)job->block_size);
    const char *part = job->partition_scheme == PARTscheme_GPT ? "gpt" :
                       job->partition_scheme == PARTscheme_MBR ? "mbr" : "auto";
    const char *argv[40];
    int n = 0;
    const char *launch_path = tool_path;
    char terminal[PATH_MAX], sibling[PATH_MAX];
    const char *tool_name = strrchr(tool_path, '/');
    int doas_mode = !use_sudo && tool_name && !strcmp(tool_name + 1, "doas");
    /* doas reads passwords from a terminal. Xterm is the standard X11
     * fallback on BSD; a configured nopass rule can also run headlessly. */
    if (doas_mode && trusted_command("xterm", terminal, sizeof(terminal)) == 0) {
        launch_path = terminal;
        argv[n++] = terminal; argv[n++] = "-T"; argv[n++] = "UnixImage authentication";
        argv[n++] = "-e"; argv[n++] = tool_path;
    } else {
        argv[n++] = tool_path;
        if (doas_mode) argv[n++] = "-n";
    }
    if (use_sudo) {
        argv[n++] = "-A";
        argv[n++] = "--";
    }
    argv[n++] = privileged_writer_path(sibling);
    argv[n++] = "--sudo-mode";
    argv[n++] = "--cli";
    argv[n++] = "-i"; argv[n++] = job->image_path;
    argv[n++] = "-d"; argv[n++] = job->device_path;
    argv[n++] = "-b"; argv[n++] = block_size_arg;
    argv[n++] = "--partition"; argv[n++] = part;
    argv[n++] = "--status-file"; argv[n++] = job->status_file;
    if (job->sync_writes) argv[n++] = "--extra-flush";
    argv[n++] = job->windows ? "--windows" : "--raw";
    if (job->windows && getenv("PATH") && strlen(getenv("PATH")) <= 8192) {
        argv[n++] = "--windows-tool-path"; argv[n++] = getenv("PATH");
    }
    if (job->target_identity[0]) {
        argv[n++] = "--expect-target"; argv[n++] = job->target_identity;
    }
    if (job->image_identity[0]) {
        argv[n++] = "--expect-image"; argv[n++] = job->image_identity;
    }
    if (job->verify) argv[n++] = "-V";
    argv[n++] = "-y";
    argv[n] = NULL;

    int pipefd[2];
    if (make_pipe(pipefd) != 0) {
        snprintf(job->last_output, sizeof(job->last_output), "Cannot create writer output pipe: %s", strerror(errno));
        goto cleanup;
    }
    pid_t pid;
    if (spawn_redirected(launch_path, argv, env, -1, pipefd[1], pipefd[1], &pid) != 0) {
        snprintf(job->last_output, sizeof(job->last_output), "Cannot start privileged writer: %s", strerror(errno));
        close(pipefd[0]); close(pipefd[1]); goto cleanup;
    }

    close(pipefd[1]);
    for (;;) {
        char buf[512];
        ssize_t nr = read(pipefd[0], buf, sizeof(buf));
        if (nr < 0) { if (errno == EINTR) continue; break; }
        if (nr == 0) break;
        size_t copy_len = (size_t)nr, cur_len = strlen(job->last_output);
        if (cur_len + copy_len >= sizeof(job->last_output)) {
            size_t drop = cur_len + copy_len - sizeof(job->last_output) + 1;
            if (drop > cur_len) drop = cur_len;
            memmove(job->last_output, job->last_output + drop, cur_len - drop + 1);
            cur_len = strlen(job->last_output);
            if (copy_len >= sizeof(job->last_output) - cur_len)
                copy_len = sizeof(job->last_output) - cur_len - 1;
        }
        memcpy(job->last_output + cur_len, buf, copy_len);
        job->last_output[cur_len + copy_len] = '\0';
    }
    close(pipefd[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) { if (errno == EINTR) continue; goto cleanup; }
    result = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
cleanup:
    if (helper_path) unlink(helper_path);
    if (helper_dir) rmdir(helper_dir);
    g_free(helper_path);
    g_free(helper_dir);
    g_strfreev(env);
    return result;
}

static int run_privileged_cli_write(privileged_write_job_t *job) {
    char tool_path[PATH_MAX];
    const char *tool = gui_privilege_tool();
    if (!tool || trusted_command(tool, tool_path, sizeof(tool_path)) != 0) {
        snprintf(job->last_output, sizeof(job->last_output), "Install sudo or doas to authenticate graphical disk writes");
        return 127;
    }
    return launch_privileged_cli_write(job, tool_path, strcmp(tool, "sudo") == 0);
}

static gboolean privileged_write_finished(gpointer user_data) {
    privileged_write_job_t *job = user_data;
    if (job->poll_id) g_source_remove(job->poll_id);
    privileged_status_poll(job);
    if (job->result == 0 && job->final_state != STATE_COMPLETE) {
        job->result = -1;
        if (!job->last_output[0])
            snprintf(job->last_output, sizeof(job->last_output), "The privileged writer did not report a completed disk write.");
    }
    close(job->status_descriptor);
    unlink(job->status_file);
    app.privileged_job = NULL;
    app.running = 0;
    update_write_enabled();
    gtk_widget_set_sensitive(app.cancel_button, FALSE);
    gtk_label_set_text(GTK_LABEL(app.speed_label), "—");
    gtk_label_set_text(GTK_LABEL(app.eta_label), "—");

    gboolean cancelled = job->cancel_requested && job->result != 0;
    const char *status = job->result == 0 ? "Complete!" : cancelled ? "Cancelled" : "Write failed";
    gtk_label_set_text(GTK_LABEL(app.status_label), status);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), status);
    if (job->result == 0) gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app.progress_bar), 1.0);

    if (!cancelled) {
        GtkWidget *dialog = gtk_message_dialog_new(
            GTK_WINDOW(app.window), GTK_DIALOG_MODAL,
            job->result == 0 ? GTK_MESSAGE_INFO : GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
            "%s", job->result == 0 ? "Image written successfully." :
            job->status_seen ? "Image write failed." : "Administrator authentication or writer startup failed.");
        if (job->result != 0 && job->last_output[0])
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", job->last_output);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
    }
    free(job);
    return G_SOURCE_REMOVE;
}

static void *privileged_write_thread(void *arg) {
    privileged_write_job_t *job = arg;
    job->result = run_privileged_cli_write(job);
    g_idle_add(privileged_write_finished, job);
    return NULL;
}

static void show_gui_error(const char *message) {
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(app.window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK, "%s", message);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

static const size_t gui_block_sizes[] = {
    512, 4 * 1024, 64 * 1024, 1024 * 1024, 4 * 1024 * 1024,
    8 * 1024 * 1024, 16 * 1024 * 1024, 32 * 1024 * 1024
};

void on_write_clicked(GtkButton *button, gpointer user_data) {
    (void)button; (void)user_data;
    if (app.running || app.timer_id || app.chooser_open || !selection_ready()) return;
    if (!valid_target_device_path(app.selected_device->path)) {
        show_gui_error("The selected disk is no longer available. Refresh the device list.");
        return;
    }

    int windows = gui_windows_mode();
    if (windows && geteuid() != 0) {
        char tool[PATH_MAX];
        if ((user_tool("7zz", tool) && user_tool("7z", tool)) || user_tool("mformat", tool) ||
            user_tool("mcopy", tool) || user_tool("mdir", tool)) {
            show_gui_error("Windows installer mode requires 7-Zip and mtools. Run the installer with --windows-tools to install the media utilities.");
            return;
        }
    }
    char size[32];
    format_size(app.selected_device->size, size, sizeof(size));
    gchar *image_name = g_filename_display_basename(app.image.path);
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(app.window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE,
        "Erase %s and write the selected image?", app.selected_device->path);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
        "Device: %s (%s)\nType: %s\nImage: %s\n\nAll existing data on this drive will be lost.%s",
        app.selected_device->model[0] ? app.selected_device->model : app.selected_device->path,
        size, removability_name(app.selected_device->removability), image_name, app.image.is_windows && !windows ?
        "\nA raw copy of a Windows installer ISO may not be bootable." : windows ?
        "\nWindows UEFI media will be prepared and checked before the drive is erased." : "");
    g_free(image_name);
    gtk_dialog_add_button(GTK_DIALOG(dialog), "_Cancel", GTK_RESPONSE_CANCEL);
    GtkWidget *erase_button = gtk_dialog_add_button(GTK_DIALOG(dialog), "_Erase and Write", GTK_RESPONSE_ACCEPT);
    gtk_style_context_add_class(gtk_widget_get_style_context(erase_button), GTK_STYLE_CLASS_DESTRUCTIVE_ACTION);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (response != GTK_RESPONSE_ACCEPT) return;

    memset(&app.ctx, 0, sizeof(app.ctx));
    atomic_init(&app.ctx.cancelled, 0);
    app.ctx.bytes_total = app.image.compressed ? 0 : app.image.size;
    app.ctx.verify = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app.verify_check));
    app.ctx.sync_writes = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app.sync_check));
    app.ctx.mode = windows ? WRITE_MODE_WINDOWS : WRITE_MODE_RAW;
    int part = gtk_combo_box_get_active(GTK_COMBO_BOX(app.partition_combo));
    app.ctx.partition_scheme = part >= PARTscheme_AUTO && part <= PARTscheme_GPT ?
                               (partition_scheme_t)part : PARTscheme_AUTO;
    int block = gtk_combo_box_get_active(GTK_COMBO_BOX(app.blocksize_combo));
    app.ctx.block_size = block >= 0 && (size_t)block < sizeof(gui_block_sizes) / sizeof(gui_block_sizes[0]) ?
                         gui_block_sizes[block] : DEFAULT_BLOCK_SIZE;

    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app.progress_bar), 0.0);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), "Preparing");
    gtk_label_set_text(GTK_LABEL(app.speed_label), "—");
    gtk_label_set_text(GTK_LABEL(app.eta_label), "—");
    if (geteuid() != 0) {
        if (!gui_privilege_tool()) {
            show_gui_error("Administrator authentication is unavailable. Install sudo or doas to enable graphical writes.");
            return;
        }
        privileged_write_job_t *job = calloc(1, sizeof(*job));
        if (!job) { show_gui_error("Cannot allocate a writer job."); return; }
        snprintf(job->image_path, sizeof(job->image_path), "%s", app.image.path);
        snprintf(job->device_path, sizeof(job->device_path), "%s", app.selected_device->path);
        device_identity(app.selected_device, job->target_identity, sizeof(job->target_identity));
        source_identity(&app.image.source_stat, job->image_identity, sizeof(job->image_identity));
        job->verify = app.ctx.verify;
        job->sync_writes = app.ctx.sync_writes;
        job->windows = windows;
        job->partition_scheme = app.ctx.partition_scheme;
        job->block_size = app.ctx.block_size;

        char status_template[] = "/tmp/uniximage-status-XXXXXX";
        job->status_descriptor = mkstemp(status_template);
        if (job->status_descriptor < 0 || fcntl(job->status_descriptor, F_SETFD, FD_CLOEXEC) != 0) {
            if (job->status_descriptor >= 0) {
                close(job->status_descriptor); unlink(status_template);
            }
            free(job);
            show_gui_error("Cannot create the privileged writer status channel.");
            return;
        }
        snprintf(job->status_file, sizeof(job->status_file), "%s", status_template);
        app.privileged_job = job;
        app.running = 1;
        update_write_enabled();
        gtk_widget_set_sensitive(app.cancel_button, TRUE);
        gtk_label_set_text(GTK_LABEL(app.status_label), "Waiting for administrator authentication...");
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(app.progress_bar));
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), "Authenticating");
        job->poll_id = g_timeout_add(200, privileged_status_poll, job);
        pthread_t thread;
        if (pthread_create(&thread, NULL, privileged_write_thread, job) != 0) {
            g_source_remove(job->poll_id);
            close(job->status_descriptor);
            unlink(job->status_file);
            free(job);
            app.privileged_job = NULL;
            app.running = 0;
            update_write_enabled();
            gtk_widget_set_sensitive(app.cancel_button, FALSE);
            show_gui_error("Cannot start privileged writer.");
            return;
        }
        pthread_detach(thread);
        return;
    }

    app.running = 1;
    update_write_enabled();
    gtk_widget_set_sensitive(app.cancel_button, TRUE);
    if (pthread_create(&app.write_thread, NULL, write_thread, NULL) != 0) {
        app.running = 0;
        update_write_enabled();
        gtk_widget_set_sensitive(app.cancel_button, FALSE);
        show_gui_error("Cannot start writer thread.");
        return;
    }
    pthread_detach(app.write_thread);
    app.timer_id = g_timeout_add(150, update_progress, NULL);
}

static void request_gui_cancel(void) {
    if (!app.running) return;
    if (app.privileged_job) {
        privileged_write_job_t *job = app.privileged_job;
        struct flock lock = {0};
        lock.l_type = F_WRLCK;
        lock.l_whence = SEEK_SET;
        lock.l_start = STATUS_CANCEL_OFFSET;
        lock.l_len = 1;
        if (fcntl(job->status_descriptor, F_SETLK, &lock) != 0) {
            show_gui_error("Cannot send cancellation request to the writer.");
            return;
        }
        job->cancel_requested = 1;
    } else app.ctx.cancelled = 1;
    gtk_label_set_text(GTK_LABEL(app.status_label), "Cancellation requested...");
    gtk_widget_set_sensitive(app.cancel_button, FALSE);
}

void on_cancel_clicked(GtkButton *button, gpointer user_data) {
    (void)button; (void)user_data;
    if (!app.running) return;
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(app.window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
        "Cancel the current write?");
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_NO);
    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (response == GTK_RESPONSE_YES) request_gui_cancel();
}

static gboolean on_window_delete(GtkWidget *widget, GdkEvent *event, gpointer data) {
    (void)widget; (void)event; (void)data;
    if (app.running || app.timer_id || app.chooser_open) {
        gtk_label_set_text(GTK_LABEL(app.status_label),
                           "Finish or cancel the write before closing UnixImage");
        return TRUE;
    }
    return FALSE;
}

static void on_exit_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    if (!app.running && !app.timer_id && !app.chooser_open) gtk_window_close(GTK_WINDOW(app.window));
    else gtk_label_set_text(GTK_LABEL(app.status_label),
                            "A write is active; please cancel it first");
}

static gboolean gui_signal_poll(gpointer data) {
    (void)data;
    if (!signal_received) return G_SOURCE_CONTINUE;
    if (app.running) {
        request_gui_cancel();
        signal_received = 0;
        return G_SOURCE_CONTINUE;
    }
    if (app.timer_id || app.chooser_open) return G_SOURCE_CONTINUE;
    if (app.window) gtk_window_close(GTK_WINDOW(app.window));
    return G_SOURCE_REMOVE;
}

static GtkWidget *section_label(const char *text) {
    GtkWidget *label = gtk_label_new(text);
    PangoAttrList *attributes = pango_attr_list_new();
    pango_attr_list_insert(attributes, pango_attr_weight_new(PANGO_WEIGHT_SEMIBOLD));
    gtk_label_set_attributes(GTK_LABEL(label), attributes);
    pango_attr_list_unref(attributes);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    return label;
}

static void on_window_destroyed(GtkWidget *window, gpointer unused) {
    (void)window; (void)unused;
    app.window = NULL;
    if (app.image_cancellable) g_cancellable_cancel(app.image_cancellable);
    if (!gui_application && gtk_main_level() > 0) gtk_main_quit();
}

static void add_primary_accelerator(GtkWidget *button, GtkAccelGroup *group, const char *key) {
    guint keyval;
    GdkModifierType modifiers;
    gtk_accelerator_parse(key, &keyval, &modifiers);
    gtk_widget_add_accelerator(button, "clicked", group, keyval, modifiers, GTK_ACCEL_VISIBLE);
}

void create_gui(void) {
    configure_gui_appearance();
    app.window = gui_application ? gtk_application_window_new(gui_application) : gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app.window), "UnixImage");
    gtk_window_set_default_size(GTK_WINDOW(app.window), 690, 510);
    gtk_window_set_icon_name(GTK_WINDOW(app.window), "drive-removable-media");
    gtk_container_set_border_width(GTK_CONTAINER(app.window), 18);
    g_signal_connect(app.window, "delete-event", G_CALLBACK(on_window_delete), NULL);
    g_signal_connect(app.window, "destroy", G_CALLBACK(on_window_destroyed), NULL);

    GtkAccelGroup *shortcuts = gtk_accel_group_new();
    gtk_window_add_accel_group(GTK_WINDOW(app.window), shortcuts);
    GtkWidget *main_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_add(GTK_CONTAINER(app.window), main_box);

    GtkWidget *image_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    gtk_box_pack_start(GTK_BOX(main_box), image_box, FALSE, FALSE, 0);
    GtkWidget *image_label = section_label("Disk image");
    gtk_box_pack_start(GTK_BOX(image_box), image_label, FALSE, FALSE, 0);
    GtkWidget *image_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(image_box), image_row, FALSE, FALSE, 0);
    app.image_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app.image_entry), "Choose an ISO or disk image");
    gtk_entry_set_width_chars(GTK_ENTRY(app.image_entry), 24);
    gtk_entry_set_max_width_chars(GTK_ENTRY(app.image_entry), 48);
    gtk_label_set_mnemonic_widget(GTK_LABEL(image_label), app.image_entry);
    gtk_widget_set_tooltip_text(app.image_entry, "Press Enter to inspect a typed or pasted file path.");
    g_signal_connect(app.image_entry, "changed", G_CALLBACK(on_image_entry_changed), NULL);
    g_signal_connect(app.image_entry, "activate", G_CALLBACK(on_image_entry_activate), NULL);
    gtk_box_pack_start(GTK_BOX(image_row), app.image_entry, TRUE, TRUE, 0);
    gtk_drag_dest_set(image_row, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY);
    gtk_drag_dest_add_uri_targets(image_row);
    g_signal_connect(image_row, "drag-data-received", G_CALLBACK(on_image_dropped), NULL);
    app.browse_button = gtk_button_new_with_mnemonic("_Browse…");
    g_signal_connect(app.browse_button, "clicked", G_CALLBACK(on_browse_clicked), NULL);
    add_primary_accelerator(app.browse_button, shortcuts, "<Primary>o");
    gtk_box_pack_start(GTK_BOX(image_row), app.browse_button, FALSE, FALSE, 0);

    GtkWidget *device_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    gtk_box_pack_start(GTK_BOX(main_box), device_box, TRUE, TRUE, 0);
    GtkWidget *device_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(device_box), device_header, FALSE, FALSE, 0);
    GtkWidget *device_label = section_label("Target drive");
    gtk_box_pack_start(GTK_BOX(device_header), device_label, TRUE, TRUE, 0);
    app.refresh_button = gtk_button_new_with_mnemonic("_Refresh");
    gtk_widget_set_tooltip_text(app.refresh_button, "Scan for connected drives");
    g_signal_connect(app.refresh_button, "clicked", G_CALLBACK(on_refresh_clicked), NULL);
    add_primary_accelerator(app.refresh_button, shortcuts, "<Primary>r");
    gtk_box_pack_end(GTK_BOX(device_header), app.refresh_button, FALSE, FALSE, 0);

    GtkWidget *scrolled = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scrolled), GTK_SHADOW_IN);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scrolled), 145);
    gtk_box_pack_start(GTK_BOX(device_box), scrolled, TRUE, TRUE, 0);
    app.device_store = gtk_list_store_new(6, G_TYPE_STRING, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING,
                                         G_TYPE_STRING, G_TYPE_STRING);
    app.device_list = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app.device_store));
    g_object_unref(app.device_store); /* The view retains the model. */
    gtk_label_set_mnemonic_widget(GTK_LABEL(device_label), app.device_list);
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(app.device_list), TRUE);
    gtk_tree_view_set_enable_search(GTK_TREE_VIEW(app.device_list), FALSE);
    gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(app.device_list), 5);

    GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
    g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END, "ypad", 6, NULL);
    GtkTreeViewColumn *column = gtk_tree_view_column_new_with_attributes("Drive", renderer, "text", 3, NULL);
    gtk_tree_view_column_set_expand(column, TRUE);
    gtk_tree_view_column_set_min_width(column, 130);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app.device_list), column);
    renderer = gtk_cell_renderer_text_new();
    g_object_set(renderer, "ypad", 6, NULL);
    column = gtk_tree_view_column_new_with_attributes("Type", renderer, "text", 4, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app.device_list), column);
    renderer = gtk_cell_renderer_text_new();
    g_object_set(renderer, "xalign", 1.0f, "ypad", 6, NULL);
    column = gtk_tree_view_column_new_with_attributes("Capacity", renderer, "text", 2, NULL);
    gtk_tree_view_column_set_alignment(column, 1.0f);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app.device_list), column);
    renderer = gtk_cell_renderer_text_new();
    g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, "ypad", 6, NULL);
    column = gtk_tree_view_column_new_with_attributes("Device", renderer, "text", 0, NULL);
    gtk_tree_view_column_set_min_width(column, 110);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app.device_list), column);
    GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(app.device_list));
    gtk_tree_selection_set_mode(selection, GTK_SELECTION_SINGLE);
    g_signal_connect(selection, "changed", G_CALLBACK(on_device_selected), NULL);
    gtk_container_add(GTK_CONTAINER(scrolled), app.device_list);

    GtkWidget *options = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_pack_start(GTK_BOX(main_box), options, FALSE, FALSE, 0);
    GtkWidget *option_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_box_pack_start(GTK_BOX(options), option_row, FALSE, FALSE, 0);
    app.verify_check = gtk_check_button_new_with_mnemonic("_Verify after writing");
    gtk_box_pack_start(GTK_BOX(option_row), app.verify_check, FALSE, FALSE, 0);
    app.bootable_check = gtk_check_button_new_with_label("Windows installer (UEFI)");
    gtk_widget_set_tooltip_text(app.bootable_check, "Prepare a FAT32 Windows installer with the ISO's UEFI boot files.");
    g_signal_connect(app.bootable_check, "toggled", G_CALLBACK(on_windows_mode_toggled), NULL);
    gtk_box_pack_start(GTK_BOX(option_row), app.bootable_check, FALSE, FALSE, 0);

    GtkWidget *advanced = gtk_expander_new("Advanced options");
    gtk_box_pack_start(GTK_BOX(options), advanced, FALSE, FALSE, 0);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 7);
    gtk_widget_set_margin_top(grid, 8);
    gtk_container_add(GTK_CONTAINER(advanced), grid);
    GtkWidget *block_label = gtk_label_new("Block size");
    gtk_label_set_xalign(GTK_LABEL(block_label), 0);
    gtk_grid_attach(GTK_GRID(grid), block_label, 0, 0, 1, 1);
    app.blocksize_combo = gtk_combo_box_text_new();
    const char *blocks[] = {"512 B", "4 KiB", "64 KiB", "1 MiB", "4 MiB", "8 MiB (default)", "16 MiB", "32 MiB", NULL};
    for (int i = 0; blocks[i]; ++i) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.blocksize_combo), blocks[i]);
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.blocksize_combo), 5);
    gtk_label_set_mnemonic_widget(GTK_LABEL(block_label), app.blocksize_combo);
    gtk_grid_attach(GTK_GRID(grid), app.blocksize_combo, 1, 0, 1, 1);
    GtkWidget *partition_label = gtk_label_new("Windows partition scheme");
    gtk_label_set_xalign(GTK_LABEL(partition_label), 0);
    gtk_grid_attach(GTK_GRID(grid), partition_label, 0, 1, 1, 1);
    app.partition_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.partition_combo), "Automatic");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.partition_combo), "MBR");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.partition_combo), "GPT");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.partition_combo), 0);
    gtk_grid_attach(GTK_GRID(grid), app.partition_combo, 1, 1, 1, 1);
    app.sync_check = gtk_check_button_new_with_label("Extra device flushes");
    gtk_widget_set_tooltip_text(app.sync_check, "Flush every 256 MiB during a write. A final flush is always performed.");
    gtk_grid_attach(GTK_GRID(grid), app.sync_check, 0, 2, 2, 1);

    GtkWidget *progress_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    gtk_box_pack_start(GTK_BOX(main_box), progress_box, FALSE, FALSE, 0);
    app.progress_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(app.progress_bar), TRUE);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), "Ready");
    gtk_box_pack_start(GTK_BOX(progress_box), app.progress_bar, FALSE, FALSE, 0);
    app.status_label = gtk_label_new("Choose a disk image");
    gtk_label_set_xalign(GTK_LABEL(app.status_label), 0);
    gtk_label_set_line_wrap(GTK_LABEL(app.status_label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(app.status_label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(app.status_label), 72);
    gtk_box_pack_start(GTK_BOX(progress_box), app.status_label, FALSE, FALSE, 0);
    GtkWidget *stats = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_pack_start(GTK_BOX(progress_box), stats, FALSE, FALSE, 0);
    app.speed_label = gtk_label_new("—");
    gtk_style_context_add_class(gtk_widget_get_style_context(app.speed_label), "dim-label");
    gtk_box_pack_start(GTK_BOX(stats), app.speed_label, FALSE, FALSE, 0);
    GtkWidget *eta_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_box_pack_end(GTK_BOX(stats), eta_box, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(eta_box), gtk_label_new("ETA"), FALSE, FALSE, 0);
    app.eta_label = gtk_label_new("—");
    gtk_box_pack_start(GTK_BOX(eta_box), app.eta_label, FALSE, FALSE, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(app.eta_label), "dim-label");

    gtk_box_pack_start(GTK_BOX(main_box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    GtkWidget *button_box = gtk_button_box_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_button_box_set_layout(GTK_BUTTON_BOX(button_box), GTK_BUTTONBOX_END);
    gtk_box_set_spacing(GTK_BOX(button_box), 8);
    gtk_box_pack_end(GTK_BOX(main_box), button_box, FALSE, FALSE, 0);
    GtkWidget *close_button = gtk_button_new_with_mnemonic("_Close");
    g_signal_connect(close_button, "clicked", G_CALLBACK(on_exit_clicked), NULL);
    add_primary_accelerator(close_button, shortcuts, "<Primary>w");
    add_primary_accelerator(close_button, shortcuts, "<Primary>q");
    gtk_container_add(GTK_CONTAINER(button_box), close_button);
    gtk_button_box_set_child_secondary(GTK_BUTTON_BOX(button_box), close_button, TRUE);
    app.cancel_button = gtk_button_new_with_label("Cancel write");
    gtk_widget_set_sensitive(app.cancel_button, FALSE);
    g_signal_connect(app.cancel_button, "clicked", G_CALLBACK(on_cancel_clicked), NULL);
    gtk_container_add(GTK_CONTAINER(button_box), app.cancel_button);
    app.write_button = gtk_button_new_with_mnemonic("_Write Image");
    gtk_style_context_add_class(gtk_widget_get_style_context(app.write_button), GTK_STYLE_CLASS_SUGGESTED_ACTION);
    gtk_widget_set_sensitive(app.write_button, FALSE);
    g_signal_connect(app.write_button, "clicked", G_CALLBACK(on_write_clicked), NULL);
    gtk_container_add(GTK_CONTAINER(button_box), app.write_button);
    g_object_unref(shortcuts);

    gtk_widget_show_all(app.window);
    update_device_list();
    gtk_widget_grab_focus(app.image_entry);
}

static void gui_activate(GtkApplication *application, gpointer initial_image) {
    (void)application;
    if (!app.window) {
        create_gui();
        if (initial_image) queue_image_probe(initial_image);
    } else gtk_window_present(GTK_WINDOW(app.window));
}

static void gui_open(GApplication *application, GFile **files, gint count,
                     const gchar *hint, gpointer unused) {
    (void)hint; (void)unused;
    gui_activate(GTK_APPLICATION(application), NULL);
    if (count > 0 && !app.running && !app.timer_id && !app.chooser_open) {
        gchar *path = g_file_get_path(files[0]);
        if (path) queue_image_probe(path);
        g_free(path);
    }
}

static void gui_quit_action(GSimpleAction *action, GVariant *parameter, gpointer unused) {
    (void)action; (void)parameter; (void)unused;
    if (app.window) on_exit_clicked(NULL, NULL);
}

#endif

static int reexec_with_privilege(int argc, char *argv[]) {
    const char *tools[] = {"sudo", "doas",
#if defined(__linux__)
                           "pkexec",
#endif
                           NULL};
    if (!app_exe_path[0]) {
        fprintf(stderr, "Error: cannot resolve the UnixImage executable path.\n");
        return -1;
    }

    for (int t = 0; tools[t]; t++) {
        char safe_tool[PATH_MAX];
        if (trusted_command(tools[t], safe_tool, sizeof(safe_tool)) != 0) continue;
        char **new_argv = calloc((size_t)argc + 5, sizeof(char *));
        if (!new_argv) return -1;

        int n = 0;
        new_argv[n++] = safe_tool;
        for (int i = 0; i < argc; i++) {
            new_argv[n++] = i == 0 ? app_exe_path : argv[i];
        }
        new_argv[n++] = "--sudo-mode";
        const char *user_path = getenv("PATH");
        if (user_path && strlen(user_path) <= 8192) {
            new_argv[n++] = "--windows-tool-path";
            new_argv[n++] = (char *)user_path;
        }
        new_argv[n] = NULL;

        fprintf(stderr, "Administrator privileges are required to write disk images. Trying %s...\n", tools[t]);
        char *const trusted_env[] = {
            "PATH=/usr/sbin:/usr/bin:/sbin:/bin:/usr/local/sbin:/usr/local/bin",
            "LANG=C", "LC_ALL=C", "HOME=/", "TERM=xterm", NULL
        };
        execve(safe_tool, new_argv, trusted_env);
        free(new_argv);
    }

    fprintf(stderr, "Error: writing requires root privileges. Install sudo/doas or run as root (Linux also supports pkexec).\n");
    return -1;
}

void print_usage(const char *prog) {
    printf("UnixImage - Universal Disk Image Writer v%s\n", VERSION);
    printf("Usage: %s [options] [image] [device]\n\n", prog);
    printf("Options:\n");
    printf("  -h, --help        Show this help message\n");
    printf("  -v, --version     Show version information\n");
    printf("  -l, --list        List available devices\n");
    printf("  -i, --image FILE  Specify image file\n");
    printf("  -d, --device DEV  Specify target device\n");
    printf("      --windows     Force Windows installer USB mode for ISO files\n");
    printf("      --raw         Force raw write (disable auto Windows detection)\n");
    printf("  -y, --yes         Skip confirmation prompt\n");
    printf("  -V, --verify      Verify after writing\n");
    printf("  -b, --blocksize N Set block size in bytes\n");
    printf("  --partition P     Windows USB partition scheme: auto, mbr, gpt\n");
    printf("  --extra-flush     Periodically flush while writing (slower)\n");
    printf("  --status-file F   Write machine-readable progress to file\n");
#ifndef CLI_MODE
    printf("  -c, --cli         Force CLI mode\n");
#endif
    printf("\nSupported image formats:\n");
    printf("  Raw byte streams: ISO, IMG, RAW\n");
    printf("  Single-file compressed byte streams: XZ, GZ, BZ2, ZSTD, LZ4\n");
    printf("  Windows installer ISOs: FAT32 UEFI media (requires 7-Zip, mtools, wimlib for large images)\n");
    printf("  DMG, VHD, VDI, VMDK, QCOW, ZIP and WIM require conversion first.\n");
    printf("\nDisk-write backends (platform validation required):\n");
    printf("  Linux, macOS, FreeBSD, OpenBSD, NetBSD, DragonFly BSD.\n");
    printf("  Unsupported/unknown OS disk writes are refused for safety.\n");
}

void print_version(void) {
    printf("UnixImage v%s\n", VERSION);
    printf("Universal Disk Image Writer for Unix-like Systems\n");
    printf("Running on: %s (%s)\n", get_os_name(app.os), app.os_version);
}

int list_devices_cli(void) {
    app.device_count = enumerate_devices(app.devices, MAX_DEVICES);
    if (app.device_count < 0) {
        fprintf(stderr, "Error: Device discovery failed on %s.\n", get_os_name(app.os));
        return 1;
    }
    if (app.device_count == 0) {
        printf("No accessible target disks found. Connect a drive and check permissions.\n");
        return 0;
    }
    printf("%-20s %-12s %-17s %s\n", "Device", "Size", "Type", "Model");
    for (int i = 0; i < app.device_count; i++) {
        device_t *dev = &app.devices[i];
        char size_str[32];
        format_size(dev->size, size_str, sizeof(size_str));
        printf("%-20s %-12s %-17s %s%s [%s%s%s]\n", dev->path, size_str,
               removability_name(dev->removability), dev->model,
               dev->readonly ? " [Read-only]" : "", dev->removability_reason,
               dev->bus[0] ? ", " : "", dev->bus);
    }
    return 0;
}

int cli_write(const char *image_path, const char *device_path,
              int verify, int skip_confirm, size_t block_size,
              partition_scheme_t partition_scheme, int extra_flush) {
    char normalized[MAX_PATH_LEN];
#if defined(__APPLE__)
    if (macos_raw_path(device_path, normalized, sizeof(normalized)) != 0) {
        fprintf(stderr, "Error: Select a whole external disk such as /dev/disk4 or /dev/rdisk4.\n");
        return 1;
    }
    device_path = normalized;
#else
    if (realpath(device_path, normalized)) device_path = normalized;
#endif
    if (!valid_target_device_path(device_path)) {
        fprintf(stderr, "Error: Target is not a block/raw device: %s\n", device_path);
        return 1;
    }

    char error[512];
    int windows_hint = cli_force_raw ? 0 : cli_force_windows ? 3 : -1;
    if (inspect_image(image_path, windows_hint, &app.image, NULL, NULL, error, sizeof(error)) != 0) {
        fprintf(stderr, "Error: %s (%s)\n", error, image_path);
        return 1;
    }
    if (cli_expected_image) {
        char identity[192];
        source_identity(&app.image.source_stat, identity, sizeof(identity));
        if (strcmp(identity, cli_expected_image) != 0) {
            fprintf(stderr, "Error: Image changed after confirmation. Select it again.\n");
            return 1;
        }
    }
    if (app.image.is_windows && !windows_mode_supported()) {
        fprintf(stderr, "Error: Windows installer mode is unavailable on this host. Use --raw explicitly for a raw copy.\n");
        return 1;
    }
    app.selected_device = NULL;
    app.device_count = enumerate_devices(app.devices, MAX_DEVICES);
    for (int i = 0; i < app.device_count; ++i) {
        if (!strcmp(app.devices[i].path, device_path)) {
            app.selected_device = &app.devices[i];
            break;
        }
    }
    if (!app.selected_device) {
        fprintf(stderr, "Error: %s is not an available enumerated whole disk.\n", device_path);
        return 1;
    }
    const device_t *target = app.selected_device;
    if (cli_expected_target) {
        char identity[128];
        device_identity(target, identity, sizeof(identity));
        if (strcmp(identity, cli_expected_target) != 0) {
            fprintf(stderr, "Error: Target changed after confirmation. Refresh the device list and select it again.\n");
            return 1;
        }
    }
    if (target->readonly || !target->size || !target->sector_size) {
        fprintf(stderr, "Error: Target is read-only or its geometry is unknown.\n");
        return 1;
    }
    if (!app.image.compressed && !app.image.is_windows && app.image.size > target->size) {
        fprintf(stderr, "Error: Image is larger than target device.\n");
        return 1;
    }
    if (target_is_unsafe(device_path)) {
        fprintf(stderr, "Error: Cannot safely prove the target is separate from the system disk.\n");
        return 1;
    }
    char img_size[32], dev_size[32];
    format_size(app.image.size, img_size, sizeof(img_size));
    format_size(target->size, dev_size, sizeof(dev_size));
    printf("Image:  %s (%s, %s)\n", image_path, img_size, get_image_type_name(app.image.type));
    printf("Device: %s (%s, %s)\n", device_path, dev_size, target->model);
    printf("Type:   %s (%s)\n", removability_name(target->removability), target->removability_reason);
    if (app.image.is_windows) printf("Mode:   Windows installer USB (FAT32, UEFI)\n");
    else if (app.image.compressed) printf("Mode:   Decompress while writing (%s)\n", get_image_type_name(app.image.type));
    else printf("Mode:   Raw disk image write\n");
    if (!skip_confirm) {
        printf("\nWARNING: All data on %s will be destroyed!\n", device_path);
        printf("Type 'yes' to continue: ");
        fflush(stdout);
        char response[16];
        if (!fgets(response, sizeof(response), stdin) ||
            (strcmp(response, "yes\n") && strcmp(response, "yes\r\n") && strcmp(response, "yes"))) {
            printf("Aborted.\n");
            return 1;
        }
    }
    memset(&app.ctx, 0, sizeof(write_context_t));
    atomic_init(&app.ctx.cancelled, 0);
    app.ctx.bytes_total = app.image.compressed ? 0 : app.image.size;
    app.ctx.mode = app.image.is_windows ? WRITE_MODE_WINDOWS : WRITE_MODE_RAW;
    app.ctx.verify = verify;
    app.ctx.block_size = block_size;
    app.ctx.partition_scheme = partition_scheme;
    app.ctx.sync_writes = extra_flush;
    app.running = 1;
    snprintf(app.ctx.message, sizeof(app.ctx.message), "Starting writer...");
    write_status_snapshot(&app.ctx);
    pthread_t thread;
    int thread_error = pthread_create(&thread, NULL, write_thread, NULL);
    if (thread_error != 0) {
        fprintf(stderr, "Error: Cannot start writer: %s\n", strerror(thread_error));
        app.running = 0;
        return 1;
    }

    int interactive = isatty(STDOUT_FILENO);
    time_t last_update = 0;
    while (app.running) {
        time_t now = time(NULL);
        if (now != last_update && status_fd < 0) {
            pthread_mutex_lock(&app.mutex);
            double progress = app.ctx.progress, rate = app.ctx.speed;
            time_t remaining = app.ctx.eta;
            int streaming = app.ctx.state == STATE_WRITING && !app.ctx.bytes_total;
            char message[sizeof(app.ctx.message)];
            snprintf(message, sizeof(message), "%s", app.ctx.message);
            pthread_mutex_unlock(&app.mutex);
            char speed[32], eta[32], percent[32];
            format_speed(rate, speed, sizeof(speed));
            format_time(remaining, eta, sizeof(eta));
            if (streaming) snprintf(percent, sizeof(percent), "streaming");
            else snprintf(percent, sizeof(percent), "%5.1f%%", progress);
            printf("%s[%s] %s @ %s  ETA: %s    %s", interactive ? "\r" : "",
                   percent, message, rate > 0 ? speed : "--", remaining > 0 ? eta : "--",
                   interactive ? "" : "\n");
            fflush(stdout);
            last_update = now;
        }
        struct timespec pause = {0, 100000000L};
        nanosleep(&pause, NULL);
    }
    pthread_join(thread, NULL);
    if (interactive) printf("\n");
    if (app.ctx.state == STATE_COMPLETE) {
        printf("Success! Image written successfully.\n");
        return 0;
    }
    if (app.ctx.state == STATE_CANCELLED) printf("Cancelled.\n");
    else fprintf(stderr, "Error: %s\n", app.ctx.message);
    return 1;
}

int main(int argc, char *argv[]) {
    setlocale(LC_ALL, "");
    /* The GUI and elevated writer exchange numeric progress in a fixed format. */
    setlocale(LC_NUMERIC, "C");
    if (argc > 1 && !strcmp(argv[1], WINDOWS_WORKER_ARG))
        return prepare_windows_volume_main(argc, argv);

#ifndef CLI_MODE
    if (argc > 1 && strcmp(argv[1], "--sudo-askpass") == 0)
        return sudo_askpass(argc, argv);
#endif

    memset(&app, 0, sizeof(app_t));
    atomic_init(&app.running, 0);
    if (argc > 0) remember_executable_path(argv[0]);
    pthread_mutex_init(&app.mutex, NULL);

    app.os = detect_os();
    get_os_version(app.os_version, sizeof(app.os_version));
    strncpy(app.os_name, get_os_name(app.os), sizeof(app.os_name) - 1);
    app.is_root = (geteuid() == 0);

    /* stderr is the default diagnostic channel; no privileged /tmp log files. */
    app.log_file = NULL;

    log_message("INFO", "UnixImage v%s starting on %s", VERSION, app.os_name);

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    int cli_mode = 0;
    int list_only = 0;
    int skip_confirm = 0;
    int verify = 0;
    int extra_flush = 0;
    partition_scheme_t partition_scheme = PARTscheme_AUTO;
    size_t block_size = DEFAULT_BLOCK_SIZE;
    char *image_file = NULL;
    char *device_file = NULL;
    char *status_file = NULL;
    int force_windows = 0, force_raw = 0;
    
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            print_version();
            return 0;
        } else if (strcmp(argv[i], "-l") == 0 || strcmp(argv[i], "--list") == 0) {
            list_only = 1;
        } else if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--cli") == 0) {
#ifndef CLI_MODE
            cli_mode = 1;
#endif
        } else if (strcmp(argv[i], "-y") == 0 || strcmp(argv[i], "--yes") == 0) {
            skip_confirm = 1;
        } else if (strcmp(argv[i], "--sudo-mode") == 0) {
            app.sudo_mode = 1;
        } else if (strcmp(argv[i], "--windows") == 0) {
            force_windows = 1;
        } else if (strcmp(argv[i], "--raw") == 0) {
            force_raw = 1;
        } else if (strcmp(argv[i], "--extra-flush") == 0) {
            extra_flush = 1;
        } else if (strcmp(argv[i], "--partition") == 0 && i + 1 < argc) {
            const char *pname = argv[++i];
            if (strcmp(pname, "gpt") == 0) partition_scheme = PARTscheme_GPT;
            else if (strcmp(pname, "mbr") == 0) partition_scheme = PARTscheme_MBR;
            else if (strcmp(pname, "auto") == 0) partition_scheme = PARTscheme_AUTO;
            else { fprintf(stderr, "Invalid partition scheme: %s\n", pname); return 2; }
        } else if (strcmp(argv[i], "--status-file") == 0 && i + 1 < argc) {
            status_file = argv[++i];
        } else if (strcmp(argv[i], "--expect-target") == 0 && i + 1 < argc) {
            cli_expected_target = argv[++i];
        } else if (strcmp(argv[i], "--expect-image") == 0 && i + 1 < argc) {
            cli_expected_image = argv[++i];
        } else if (strcmp(argv[i], "--windows-tool-path") == 0 && i + 1 < argc) {
            /* Only the credential-dropped Windows preparation child sees this
             * search path. All elevated disk commands use trusted_command(). */
            cli_windows_tool_path = argv[++i];
            if (strlen(cli_windows_tool_path) > 8192) return 2;
        } else if (strcmp(argv[i], "-V") == 0 || strcmp(argv[i], "--verify") == 0) {
            verify = 1;
        } else if ((strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--blocksize") == 0) 
                   && i + 1 < argc) {
            const char *arg = argv[++i];
            char *end = NULL;
            errno = 0;
            unsigned long long requested = strtoull(arg, &end, 10);
            if (errno || !end || *end || requested < MIN_BLOCK_SIZE || requested > MAX_BLOCK_SIZE) {
                fprintf(stderr, "Invalid block size. Must be 512 through %u bytes.\n", (unsigned)MAX_BLOCK_SIZE);
                return 2;
            }
            block_size = (size_t)requested;
        } else if ((strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--image") == 0) 
                   && i + 1 < argc) {
            image_file = argv[++i];
        } else if ((strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--device") == 0) 
                   && i + 1 < argc) {
            device_file = argv[++i];
        } else if (argv[i][0] != '-') {
            if (!image_file) image_file = argv[i];
            else if (!device_file) device_file = argv[i];
            else { fprintf(stderr, "Too many positional arguments.\n"); return 2; }
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 2;
        }
    }
    
    if (list_only) {
        int result = list_devices_cli();
        if (app.log_file) fclose(app.log_file);
        return result;
    }
    
#ifdef CLI_MODE
    cli_mode = 1;
#else
    if (image_file && device_file) {
        cli_mode = 1;
    }
#endif

    if (status_file && app.is_root) {
        if (strlen(status_file) >= sizeof(status_file_path) ||
            (status_fd = open_status_channel(status_file)) < 0) {
            fprintf(stderr, "Unsafe status file refused: %s\n", strerror(errno));
            return 1;
        }
        snprintf(status_file_path, sizeof(status_file_path), "%s", status_file);
    }

    if (cli_mode) {
        if (force_raw && force_windows) {
            fprintf(stderr, "Cannot specify both --raw and --windows.\n"); return 2;
        }
        if (!image_file || !device_file) {
            fprintf(stderr, "Error: Image and device must be specified in CLI mode.\n");
            fprintf(stderr, "Use -h for help.\n");
            if (app.log_file) fclose(app.log_file);
            return 1;
        }
        if (!disk_writes_supported()) {
            fprintf(stderr, "Error: Disk-writing backend unavailable on %s.\n", get_os_name(app.os));
            return 1;
        }
        if (force_windows && !windows_mode_supported()) {
            fprintf(stderr, "Error: Windows installer mode is unavailable on this host.\n");
            return 1;
        }
        
        if (!app.is_root && app.sudo_mode) {
            fprintf(stderr, "Error: authentication did not grant root privileges.\n");
            return 1;
        }
        if (!app.is_root) {
            if (app.log_file) fclose(app.log_file);
            pthread_mutex_destroy(&app.mutex);
            return reexec_with_privilege(argc, argv) == 0 ? 0 : 1;
        }
        
        cli_force_windows = force_windows;
        cli_force_raw = force_raw;
        int ret = cli_write(image_file, device_file, verify, skip_confirm, block_size,
                            partition_scheme, extra_flush);
        if (status_fd >= 0) { close(status_fd); status_fd = -1; }
        if (app.log_file) fclose(app.log_file);
        pthread_mutex_destroy(&app.mutex);
        return ret;
    }
    
#ifndef CLI_MODE
    g_set_application_name("UnixImage");
    gtk_disable_setlocale();
    if (!gtk_init_check(NULL, NULL)) {
        fprintf(stderr, "Cannot open the graphical display. Use --cli with an image and device, or --list.\n");
        pthread_mutex_destroy(&app.mutex);
        return 1;
    }
    gui_application = gtk_application_new("com.robertflexx.uniximage",
                                          G_APPLICATION_NON_UNIQUE | G_APPLICATION_HANDLES_OPEN);
    GSimpleAction *quit = g_simple_action_new("quit", NULL);
    g_signal_connect(quit, "activate", G_CALLBACK(gui_quit_action), NULL);
    g_action_map_add_action(G_ACTION_MAP(gui_application), G_ACTION(quit));
    g_object_unref(quit);
    g_signal_connect(gui_application, "activate", G_CALLBACK(gui_activate), image_file);
    g_signal_connect(gui_application, "open", G_CALLBACK(gui_open), NULL);
    g_timeout_add(200, gui_signal_poll, NULL);
    int gui_result = g_application_run(G_APPLICATION(gui_application), 1, argv);
    if (app.image_cancellable) g_cancellable_cancel(app.image_cancellable);
    g_clear_object(&app.image_cancellable);
    g_clear_object(&gui_application);
    pthread_mutex_destroy(&app.mutex);
    return gui_result;
#else
    print_usage(argv[0]);
#endif
    
    if (app.log_file) {
        fclose(app.log_file);
    }
    
    pthread_mutex_destroy(&app.mutex);
    
    return 0;
}
