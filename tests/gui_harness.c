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
