/*
 * mimeapp.c — what GNOME 2.6 (gnome-vfs) opens a file with: its MIME type, the default
 * application (double click in Nautilus) and the short list ("Open with" of the right click).
 * Checks the file associations of a server (MIME types, applications): mimeapp FILE...
 * Build (Solaris 10, Sun C): cc -O -o mimeapp mimeapp.c `pkg-config --cflags --libs gnome-vfs-2.0`
 */
#include <stdio.h>
#include <libgnomevfs/gnome-vfs.h>
#include <libgnomevfs/gnome-vfs-mime-handlers.h>

int main(int argc, char **argv)
{
    int i;
    gnome_vfs_init();
    for (i = 1; i < argc; i++) {
        char *uri = gnome_vfs_get_uri_from_local_path(argv[i]);
        const char *mt = gnome_vfs_get_mime_type(uri);
        GnomeVFSMimeApplication *d = mt ? gnome_vfs_mime_get_default_application(mt) : 0;
        GList *l = mt ? gnome_vfs_mime_get_short_list_applications(mt) : 0, *p;
        printf("%s\t%s\tdefault=%s\tlist=", argv[i], mt ? mt : "?", d ? d->id : "-");
        for (p = l; p; p = p->next) printf("%s%s", ((GnomeVFSMimeApplication *)p->data)->id, p->next ? "," : "");
        printf("\n");
    }
    return 0;
}
