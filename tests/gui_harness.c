/* Drive GTK's real asynchronous image-selection flow without writing disks. */
#define main uniximage_application_main
#include "../uniximage.c"
#undef main

static const char *expected_path;
static int result = 1;
static int ticks;
static int prompt_seen;

static gboolean check_image(gpointer data) {
    (void)data;
    ++ticks;
    if (app.image_probing) return G_SOURCE_CONTINUE;
    if (!app.image_error[0] && !strcmp(app.image.path, expected_path) &&
        app.image.type == IMG_IMG && app.image.size > 0 && ticks > 0 &&
        !gtk_widget_get_sensitive(app.write_button)) result = 0;
    gtk_main_quit();
    return G_SOURCE_REMOVE;
}

static gboolean timeout_test(gpointer data) {
    (void)data;
    gtk_main_quit();
    return G_SOURCE_REMOVE;
}

static gboolean respond_to_prompt(gpointer data) {
    int accept = GPOINTER_TO_INT(data);
    GList *windows = gtk_window_list_toplevels();
    for (GList *item = windows; item; item = item->next) {
        GtkWidget *widget = item->data;
        if (!GTK_IS_DIALOG(widget) || !gtk_widget_get_visible(widget)) continue;
        GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(widget));
        GList *children = gtk_container_get_children(GTK_CONTAINER(content));
        for (GList *child = children; child; child = child->next) {
            if (!GTK_IS_ENTRY(child->data)) continue;
            GtkEntry *entry = GTK_ENTRY(child->data);
            if (!gtk_entry_get_visibility(entry)) {
                prompt_seen = 1;
                if (accept) gtk_entry_set_text(entry, "test-password");
            }
        }
        g_list_free(children);
        gtk_dialog_response(GTK_DIALOG(widget), accept && prompt_seen ? GTK_RESPONSE_OK : GTK_RESPONSE_CANCEL);
        break;
    }
    g_list_free(windows);
    return prompt_seen ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}

int main(int argc, char **argv) {
    if (!gtk_init_check(NULL, NULL)) return 77;
    if (argc == 2 && !strcmp(argv[1], "theme")) {
        g_unsetenv("GTK_THEME");
        GtkSettings *settings = gtk_settings_get_default();
        gboolean dark = FALSE;
        apply_color_scheme(1);
        g_object_get(settings, "gtk-application-prefer-dark-theme", &dark, NULL);
        if (!dark) return 1;
        apply_color_scheme(2);
        g_object_get(settings, "gtk-application-prefer-dark-theme", &dark, NULL);
        if (dark) return 2;
#if defined(__APPLE__) && defined(GDK_WINDOWING_QUARTZ)
        int system_dark = macos_appearance_is_dark();
        if (system_dark < 0) return 3;
        refresh_macos_appearance(NULL);
        g_object_get(settings, "gtk-application-prefer-dark-theme", &dark, NULL);
        if (dark != (system_dark != 0)) return 4;
        /* Change only this test application's effective appearance. The Mac's
         * system preference is untouched, and the same live bridge is used. */
        typedef void *(*lookup)(const char *);
        typedef void *(*send0)(void *, void *);
        typedef void *(*send_obj)(void *, void *, void *);
        typedef void *(*send_str)(void *, void *, const char *);
        typedef void (*send_void)(void *, void *, void *);
        lookup klass = (lookup)dlsym(RTLD_DEFAULT, "objc_getClass");
        lookup selector = (lookup)dlsym(RTLD_DEFAULT, "sel_registerName");
        send0 message0 = (send0)dlsym(RTLD_DEFAULT, "objc_msgSend");
        send_obj message_obj = (send_obj)dlsym(RTLD_DEFAULT, "objc_msgSend");
        send_str message_str = (send_str)dlsym(RTLD_DEFAULT, "objc_msgSend");
        send_void message_void = (send_void)dlsym(RTLD_DEFAULT, "objc_msgSend");
        if (!klass || !selector || !message0 || !message_obj || !message_str || !message_void) return 5;
        void *application = message0(klass("NSApplication"), selector("sharedApplication"));
        const char *appearances[] = {"NSAppearanceNameDarkAqua", "NSAppearanceNameAqua"};
        for (int n = 0; n < 2; ++n) {
            void *name = message_str(klass("NSString"), selector("stringWithUTF8String:"), appearances[n]);
            void *appearance = message_obj(klass("NSAppearance"), selector("appearanceNamed:"), name);
            if (!appearance) return 6;
            message_void(application, selector("setAppearance:"), appearance);
            refresh_macos_appearance(NULL);
            g_object_get(settings, "gtk-application-prefer-dark-theme", &dark, NULL);
            if (dark != (n == 0)) return 7;
        }
        message_void(application, selector("setAppearance:"), NULL);
        refresh_macos_appearance(NULL);
#endif
        return 0;
    }
    if (argc == 2 && (!strcmp(argv[1], "accept") || !strcmp(argv[1], "cancel"))) {
        g_timeout_add(50, respond_to_prompt, GINT_TO_POINTER(!strcmp(argv[1], "accept")));
        int rc = prompt_password("Test administrator authentication");
        return prompt_seen ? rc : 2;
    }
    if (argc != 3) return 90;
    pthread_mutex_init(&app.mutex, NULL);
    atomic_init(&app.running, 0);
    /* Select a stub enumerator on the current OS. Never open actual disks. */
#if defined(__APPLE__)
    app.os = OS_LINUX;
#else
    app.os = OS_MACOS;
#endif
    create_gui();
    queue_image_probe(argv[1]);
    expected_path = argv[2];
    gtk_entry_set_text(GTK_ENTRY(app.image_entry), expected_path);
    g_signal_emit_by_name(app.image_entry, "activate");
    g_timeout_add(50, check_image, NULL);
    g_timeout_add_seconds(5, timeout_test, NULL);
    gtk_main();
    if (app.image_cancellable) g_cancellable_cancel(app.image_cancellable);
    g_clear_object(&app.image_cancellable);
    return result;
}
