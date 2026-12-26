#include <gtk/gtk.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "open";
    GtkFileChooserAction action = GTK_FILE_CHOOSER_ACTION_OPEN;
    const char *title = "Xlight GTK 3 picker smoke test";
    GtkWidget *dialog;
    gint response;
    GSList *files, *it;

    if (g_strcmp0(mode, "save") == 0)
        action = GTK_FILE_CHOOSER_ACTION_SAVE;
    else if (g_strcmp0(mode, "folder") == 0)
        action = GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER;
    else if (g_strcmp0(mode, "multi") != 0 && g_strcmp0(mode, "open") != 0) {
        fprintf(stderr, "usage: %s [open|multi|save|folder]\n", argv[0]);
        return 2;
    }

    gtk_init(&argc, &argv);
    dialog = gtk_file_chooser_dialog_new(title, NULL, action,
                                         "_Cancel", GTK_RESPONSE_CANCEL,
                                         action == GTK_FILE_CHOOSER_ACTION_SAVE ? "_Save" :
                                         action == GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER ? "_Select" : "_Open",
                                         GTK_RESPONSE_ACCEPT,
                                         NULL);
    if (g_strcmp0(mode, "multi") == 0)
        gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dialog), TRUE);
    if (action == GTK_FILE_CHOOSER_ACTION_SAVE)
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), "xlight-picker-test.txt");

    response = gtk_dialog_run(GTK_DIALOG(dialog));
    if (response == GTK_RESPONSE_ACCEPT) {
        files = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(dialog));
        for (it = files; it; it = it->next) {
            printf("SELECTED=%s\n", (const char *)it->data);
            g_free(it->data);
        }
        g_slist_free(files);
        gtk_widget_destroy(dialog);
        return 0;
    }

    puts("CANCELLED");
    gtk_widget_destroy(dialog);
    return 1;
}
