/*
 * GTK 3 / GTK 4 API transition helpers for the QEMU UI.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Only bridge operations with equivalent behavior. GTK4 event controllers,
 * menus, clipboard and native surfaces require separate implementations.
 */
#ifndef UI_GTK_COMPAT_H
#define UI_GTK_COMPAT_H

#include <gtk/gtk.h>

static inline gboolean gd_gtk_init_check(void)
{
#if GTK_MAJOR_VERSION >= 4
    return gtk_init_check();
#else
    return gtk_init_check(NULL, NULL);
#endif
}

static inline GtkWidget *gd_gtk_window_new(void)
{
#if GTK_MAJOR_VERSION >= 4
    return gtk_window_new();
#else
    return gtk_window_new(GTK_WINDOW_TOPLEVEL);
#endif
}

static inline void gd_gtk_set_focusable(GtkWidget *widget, gboolean focusable)
{
#if GTK_MAJOR_VERSION >= 4
    gtk_widget_set_focusable(widget, focusable);
#else
    gtk_widget_set_can_focus(widget, focusable);
#endif
}

static inline int gd_gtk_widget_width(GtkWidget *widget)
{
#if GTK_MAJOR_VERSION >= 4
    return gtk_widget_get_width(widget);
#else
    return gtk_widget_get_allocated_width(widget);
#endif
}

static inline int gd_gtk_widget_height(GtkWidget *widget)
{
#if GTK_MAJOR_VERSION >= 4
    return gtk_widget_get_height(widget);
#else
    return gtk_widget_get_allocated_height(widget);
#endif
}

static inline void gd_gtk_queue_draw_area(GtkWidget *widget,
                                          int x, int y, int width, int height)
{
#if GTK_MAJOR_VERSION >= 4
    /* GTK4 invalidates the widget; it does not expose GTK3 damage regions. */
    (void)x;
    (void)y;
    if (width > 0 && height > 0) {
        gtk_widget_queue_draw(widget);
    }
#else
    gtk_widget_queue_draw_area(widget, x, y, width, height);
#endif
}

static inline void gd_gtk_prepend_icon_path(const char *path)
{
#if GTK_MAJOR_VERSION >= 4
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    char **old_paths = gtk_icon_theme_get_search_path(theme);
    unsigned int len = old_paths ? g_strv_length(old_paths) : 0;
    const char **paths = g_new0(const char *, len + 2);
    unsigned int i;

    paths[0] = path;
    for (i = 0; i < len; i++) {
        paths[i + 1] = old_paths[i];
    }
    gtk_icon_theme_set_search_path(theme, paths);
    g_free(paths);
    g_strfreev(old_paths);
#else
    gtk_icon_theme_prepend_search_path(gtk_icon_theme_get_default(), path);
#endif
}

#endif /* UI_GTK_COMPAT_H */
