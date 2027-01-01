/* Exercise real image I/O with temporary regular files only. */
#define CLI_MODE
#define main uniximage_application_main
#include "../uniximage.c"
#undef main

static int test_capture(void) {
    char output[128];
    const char *args[] = {"printf", "%s\n", "first", "second", NULL};
    if (run_cmdv_capture(args, output, sizeof(output)) || strcmp(output, "first\nsecond"))
        return 1;
    if (run_cmdv_capture(args, output, 4) != -1 || errno != EOVERFLOW) return 2;
    return 0;
}

static int test_macos_metadata(void) {
    char path[64];
    if (parse_macos_external_heading("/dev/disk0 (internal, physical):", path, sizeof(path)) == 0 ||
        parse_macos_external_heading("/dev/disk4 (external, physical):", path, sizeof(path)) != 0 ||
        strcmp(path, "/dev/rdisk4") ||
        macos_raw_path("/dev/disk4s1", path, sizeof(path)) == 0) return 1;
    const char info[] =
        "   Device Identifier: disk4\n   Whole: Yes\n"
        "   Device / Media Name: Example USB\n   Disk Size: 61.5 GB (61504880640 Bytes)\n"
        "   Device Block Size: 4096 Bytes\n   Media Read-Only: No\n"
        "   Device Location: External\n   Virtual: No\n   Protocol: USB\n";
    device_t dev = {0};
    if (parse_macos_disk_info(info, &dev) || dev.size != 61504880640ULL ||
        dev.sector_size != 4096 || dev.readonly || strcmp(dev.model, "Example USB")) return 2;
    const char listing[] =
        "/dev/disk0 (internal, physical):\n"
        "/dev/disk3 (synthesized):\n"
        "   0: APFS Container Scheme\n      Physical Store disk0s2\n"
        "/dev/disk4 (external, physical):\n"
        "/dev/disk40 (external, physical):\n";
    if (macos_mount_relationship(listing, "/dev/rdisk0", "/dev/disk3s1s1") != 1 ||
        macos_mount_relationship(listing, "/dev/rdisk4", "/dev/disk3s1s1") != 0 ||
        macos_mount_relationship(listing, "/dev/rdisk4", "/dev/disk4s1") != 1 ||
        macos_mount_relationship(listing, "/dev/rdisk4", "/dev/disk40s1") != 0) return 3;
    return 0;
}

static int test_inspect(const char *path) {
    image_info_t info;
    char error[512];
    if (inspect_image(path, -1, &info, NULL, NULL, error, sizeof(error)) != 0) {
        fprintf(stderr, "%s\n", error);
        return 1;
    }
    printf("%s|%d|%" PRIu64 "\n", get_image_type_name(info.type), info.is_windows, info.size);
    return 0;
}

static int test_transfer(const char *source, const char *destination, size_t sector,
                         size_t block, uint64_t capacity, int corrupt) {
    image_info_t info;
    char error[512];
    if (inspect_image(source, 0, &info, NULL, NULL, error, sizeof(error)) != 0) return 10;
    int image_fd = open(source, O_RDONLY | O_CLOEXEC);
    int target_fd = open(destination, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (image_fd < 0 || target_fd < 0) return 11;
    unsigned char *buffer = NULL, *compare = NULL;
    if (posix_memalign((void **)&buffer, 4096, block) ||
        posix_memalign((void **)&compare, 4096, block)) return 12;
    write_context_t *ctx = &app.ctx;
    ctx->bytes_total = info.compressed ? 0 : info.size;
    pid_t child = -1;
    const char *mode;
    int fd = open_image_reader(image_fd, info.type, &child, &mode);
    if (fd < 0) return 13;
    read_ahead_t reader;
    read_ahead_start(&reader, fd, buffer, block, 4096, ctx);
    start_transfer_progress(ctx, STATE_WRITING);
    uint64_t written;
    int rc = transfer_chunks(&reader, target_fd, capacity, sector, block, NULL, ctx->bytes_total, &written);
    read_ahead_stop(&reader);
    if (rc != 0) {
        abort_image_reader(fd, child);
        return 14;
    }
    if (close_image_reader(fd, child, mode) != 0 || flush_disk(target_fd) != 0) return 15;
    if (corrupt && pwrite(target_fd, "!", 1, 0) != 1) return 16;
    if (lseek(target_fd, 0, SEEK_SET) < 0) return 17;
    fd = open_image_reader(image_fd, info.type, &child, &mode);
    if (fd < 0) return 18;
    ctx->bytes_total = written;
    read_ahead_start(&reader, fd, buffer, block, 4096, ctx);
    start_transfer_progress(ctx, STATE_VERIFYING);
    uint64_t verified;
    rc = transfer_chunks(&reader, target_fd, capacity, sector, block, compare, written, &verified);
    read_ahead_stop(&reader);
    if (rc == 0) rc = close_image_reader(fd, child, mode);
    else abort_image_reader(fd, child);
    close(image_fd);
    close(target_fd);
    free(compare);
    free(buffer);
    return rc == 0 && verified == written ? 0 : 19;
}

static int test_cancellation_channel(const char *file) {
    status_fd = open_status_channel(file);
    if (status_fd < 0) return 1;
    app.ctx.state = STATE_WRITING;
    snprintf(app.ctx.message, sizeof(app.ctx.message), "progress");
    write_status_snapshot(&app.ctx);
    int cancelled = write_cancelled(&app.ctx);
    close(status_fd);
    return cancelled ? 0 : 2;
}

static int test_stop_reader(void) {
    int fds[2];
    if (make_pipe(fds)) return 1;
    if (fcntl(fds[0], F_SETFL, O_NONBLOCK) != 0) return 2;
    unsigned char *primary = NULL;
    if (posix_memalign((void **)&primary, 4096, 1024 * 1024)) return 3;
    read_ahead_t reader;
    read_ahead_start(&reader, fds[0], primary, 1024 * 1024, 4096, &app.ctx);
    struct timespec pause = {0, 20000000L};
    nanosleep(&pause, NULL);
    read_ahead_stop(&reader);
    free(primary);
    close(fds[0]);
    close(fds[1]);
    return 0;
}

#if defined(__linux__)
static int test_windows_tree(const char *source, const char *target, const char *skip) {
    unsigned char *buffer = malloc(COPY_BLOCK_SIZE);
    if (!buffer) return 1;
    uint64_t total = 0, copied = 0;
    int rc = count_bytes_in_dir_excluding(source, skip, &total, &app.ctx);
    if (rc == 0) {
        app.ctx.mode = WRITE_MODE_WINDOWS;
        app.ctx.bytes_total = total;
        start_transfer_progress(&app.ctx, STATE_WRITING);
        rc = copy_tree_excluding(source, target, skip, &app.ctx, buffer, &copied);
    }
    free(buffer);
    return rc == 0 && copied == total ? 0 : 2;
}
#endif

int main(int argc, char **argv) {
    pthread_mutex_init(&app.mutex, NULL);
    atomic_init(&app.ctx.cancelled, 0);
    if (argc == 2 && !strcmp(argv[1], "capture")) return test_capture();
    if (argc == 2 && !strcmp(argv[1], "macos")) return test_macos_metadata();
    if (argc == 2 && !strcmp(argv[1], "stop-reader")) return test_stop_reader();
    if (argc == 3 && !strcmp(argv[1], "inspect")) return test_inspect(argv[2]);
    if (argc == 3 && !strcmp(argv[1], "cancel")) return test_cancellation_channel(argv[2]);
#if defined(__linux__)
    if (argc == 5 && !strcmp(argv[1], "windows-tree"))
        return test_windows_tree(argv[2], argv[3], argv[4]);
#endif
    if (argc == 8 && !strcmp(argv[1], "copy"))
        return test_transfer(argv[2], argv[3], (size_t)strtoull(argv[4], NULL, 10),
                             (size_t)strtoull(argv[5], NULL, 10), strtoull(argv[6], NULL, 10), atoi(argv[7]));
    return 90;
}
