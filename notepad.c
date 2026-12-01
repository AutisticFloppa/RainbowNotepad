#include <gtk/gtk.h>
#include <string.h>
#include <stdlib.h>

#define APP_NAME     "Notepad"
#define DEFAULT_FONT "Monospace 11"
#define RAINBOW_N    30

typedef struct {
    gboolean insert;
    gint     offset;
    gchar   *text;
} Action;

typedef struct {
    GtkWidget      *window;
    GtkWidget      *textview;
    GtkWidget      *status;
    GtkTextBuffer  *buffer;
    GtkCssProvider *css;
    gchar          *filename;
    gchar          *font;
    gchar          *last_find;
    gchar          *last_replace;
    GPtrArray      *undo;
    GPtrArray      *redo;
    gboolean        recording;

    gboolean        rainbow;
    gboolean        rainbow_persist;
    GtkTextTag     *rainbow_tags[RAINBOW_N];
    gint            line_count;
    GtkWidget      *rainbow_button;
    GtkWidget      *rainbow_menu;
    GtkWidget      *persist_check;
    GtkWidget      *persist_menu;
} App;

static void action_free(gpointer p)
{
    Action *a = p;
    g_free(a->text);
    g_free(a);
}

static void push_action(App *app, gboolean insert, gint offset, gchar *text)
{
    Action *a = g_new(Action, 1);
    a->insert = insert;
    a->offset = offset;
    a->text = text;
    g_ptr_array_add(app->undo, a);
}

static Action *last_undo(App *app)
{
    return app->undo->len ? g_ptr_array_index(app->undo, app->undo->len - 1) : NULL;
}

static void on_insert_text(GtkTextBuffer *buf, GtkTextIter *loc, gchar *text, gint len, App *app)
{
    (void)buf;
    if (!app->recording)
        return;

    gint   off = gtk_text_iter_get_offset(loc);
    gchar *t   = g_strndup(text, len);
    glong  n   = g_utf8_strlen(t, -1);
    Action *last = last_undo(app);

    if (last && last->insert && n == 1 &&
        !g_unichar_isspace(g_utf8_get_char(t)) &&
        last->offset + g_utf8_strlen(last->text, -1) == off) {
        gchar *joined = g_strconcat(last->text, t, NULL);
        g_free(last->text);
        g_free(t);
        last->text = joined;
    } else {
        push_action(app, TRUE, off, t);
    }
    g_ptr_array_set_size(app->redo, 0);
}

static void on_delete_range(GtkTextBuffer *buf, GtkTextIter *start, GtkTextIter *end, App *app)
{
    (void)buf;
    if (!app->recording)
        return;

    gint   so = gtk_text_iter_get_offset(start);
    gint   eo = gtk_text_iter_get_offset(end);
    gchar *t  = gtk_text_iter_get_text(start, end);
    Action *last = last_undo(app);

    if (last && !last->insert && eo - so == 1 &&
        !g_unichar_isspace(g_utf8_get_char(t))) {
        if (eo == last->offset) {
            gchar *joined = g_strconcat(t, last->text, NULL);
            g_free(last->text);
            last->text = joined;
            last->offset = so;
            g_free(t);
        } else if (so == last->offset) {
            gchar *joined = g_strconcat(last->text, t, NULL);
            g_free(last->text);
            last->text = joined;
            g_free(t);
        } else {
            push_action(app, FALSE, so, t);
        }
    } else {
        push_action(app, FALSE, so, t);
    }
    g_ptr_array_set_size(app->redo, 0);
}

static void apply_action(App *app, Action *a, gboolean reverse)
{
    GtkTextIter s, e;
    gboolean do_insert = reverse ? !a->insert : a->insert;

    app->recording = FALSE;
    gtk_text_buffer_get_iter_at_offset(app->buffer, &s, a->offset);
    if (do_insert) {
        gtk_text_buffer_insert(app->buffer, &s, a->text, -1);
    } else {
        e = s;
        gtk_text_iter_forward_chars(&e, (gint)g_utf8_strlen(a->text, -1));
        gtk_text_buffer_delete(app->buffer, &s, &e);
    }
    app->recording = TRUE;

    gtk_text_buffer_place_cursor(app->buffer, &s);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(app->textview),
                                       gtk_text_buffer_get_insert(app->buffer));
}

static void on_undo(GtkMenuItem *item, App *app)
{
    (void)item;
    if (!app->undo->len)
        return;
    Action *a = g_ptr_array_steal_index(app->undo, app->undo->len - 1);
    apply_action(app, a, TRUE);
    g_ptr_array_add(app->redo, a);
}

static void on_redo(GtkMenuItem *item, App *app)
{
    (void)item;
    if (!app->redo->len)
        return;
    Action *a = g_ptr_array_steal_index(app->redo, app->redo->len - 1);
    apply_action(app, a, FALSE);
    g_ptr_array_add(app->undo, a);
}

static void update_title(App *app)
{
    gchar *base = app->filename ? g_path_get_basename(app->filename) : g_strdup("Untitled");
    gchar *title = g_strdup_printf("%s%s - %s",
                                   gtk_text_buffer_get_modified(app->buffer) ? "*" : "",
                                   base, APP_NAME);
    gtk_window_set_title(GTK_WINDOW(app->window), title);
    g_free(title);
    g_free(base);
}

static void update_status(App *app)
{
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(app->buffer, &it, gtk_text_buffer_get_insert(app->buffer));
    gchar *s = g_strdup_printf("Ln %d, Col %d    |    %d characters",
                               gtk_text_iter_get_line(&it) + 1,
                               gtk_text_iter_get_line_offset(&it) + 1,
                               gtk_text_buffer_get_char_count(app->buffer));
    gtk_label_set_text(GTK_LABEL(app->status), s);
    g_free(s);
}

static void error_dialog(App *app, const gchar *msg, const gchar *detail)
{
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app->window), GTK_DIALOG_MODAL,
                                          GTK_MESSAGE_ERROR, GTK_BUTTONS_OK, "%s", msg);
    if (detail)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", detail);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

static void set_buffer_text(App *app, const gchar *text)
{
    GtkTextIter start;
    app->recording = FALSE;
    gtk_text_buffer_set_text(app->buffer, text, -1);
    app->recording = TRUE;
    g_ptr_array_set_size(app->undo, 0);
    g_ptr_array_set_size(app->redo, 0);
    gtk_text_buffer_get_start_iter(app->buffer, &start);
    gtk_text_buffer_place_cursor(app->buffer, &start);
    gtk_text_buffer_set_modified(app->buffer, FALSE);
}

static void set_filename(App *app, const gchar *path)
{
    g_free(app->filename);
    app->filename = path ? g_strdup(path) : NULL;
    update_title(app);
}

static gboolean save_to(App *app, const gchar *path)
{
    GtkTextIter s, e;
    GError *err = NULL;
    gtk_text_buffer_get_bounds(app->buffer, &s, &e);
    gchar *text = gtk_text_buffer_get_text(app->buffer, &s, &e, FALSE);

    gboolean ok = g_file_set_contents(path, text, -1, &err);
    g_free(text);
    if (!ok) {
        error_dialog(app, "Could not save file", err->message);
        g_error_free(err);
        return FALSE;
    }
    set_filename(app, path);
    gtk_text_buffer_set_modified(app->buffer, FALSE);
    return TRUE;
}

static gboolean do_save_as(App *app)
{
    GtkWidget *d = gtk_file_chooser_dialog_new("Save As", GTK_WINDOW(app->window),
                                               GTK_FILE_CHOOSER_ACTION_SAVE,
                                               "_Cancel", GTK_RESPONSE_CANCEL,
                                               "_Save", GTK_RESPONSE_ACCEPT, NULL);
    GtkFileChooser *fc = GTK_FILE_CHOOSER(d);
    gtk_file_chooser_set_do_overwrite_confirmation(fc, TRUE);
    if (app->filename)
        gtk_file_chooser_set_filename(fc, app->filename);
    else
        gtk_file_chooser_set_current_name(fc, "Untitled.txt");

    gboolean ok = FALSE;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        gchar *path = gtk_file_chooser_get_filename(fc);
        ok = save_to(app, path);
        g_free(path);
    }
    gtk_widget_destroy(d);
    return ok;
}

static gboolean do_save(App *app)
{
    return app->filename ? save_to(app, app->filename) : do_save_as(app);
}

static gboolean confirm_discard(App *app)
{
    if (!gtk_text_buffer_get_modified(app->buffer))
        return TRUE;

    gchar *base = app->filename ? g_path_get_basename(app->filename) : g_strdup("Untitled");
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app->window), GTK_DIALOG_MODAL,
                                          GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
                                          "Save changes to \"%s\"?", base);
    g_free(base);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
                                             "Your changes will be lost if you don't save them.");
    gtk_dialog_add_buttons(GTK_DIALOG(d),
                           "Do_n't Save", GTK_RESPONSE_NO,
                           "_Cancel", GTK_RESPONSE_CANCEL,
                           "_Save", GTK_RESPONSE_YES, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_YES);
    gint r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);

    if (r == GTK_RESPONSE_YES)
        return do_save(app);
    return r == GTK_RESPONSE_NO;
}

static void load_file(App *app, const gchar *path)
{
    gchar *contents = NULL;
    gsize len = 0;
    GError *err = NULL;

    if (!g_file_get_contents(path, &contents, &len, &err)) {
        if (g_error_matches(err, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
            set_buffer_text(app, "");
            set_filename(app, path);
        } else {
            error_dialog(app, "Could not open file", err->message);
        }
        g_error_free(err);
        return;
    }

    if (!g_utf8_validate(contents, (gssize)len, NULL)) {
        gchar *conv = g_convert(contents, (gssize)len, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
        if (conv) {
            g_free(contents);
            contents = conv;
        }
    }
    set_buffer_text(app, contents);
    g_free(contents);
    set_filename(app, path);
}

static void on_new(GtkMenuItem *item, App *app)
{
    (void)item;
    if (!confirm_discard(app))
        return;
    set_buffer_text(app, "");
    set_filename(app, NULL);
}

static void on_open(GtkMenuItem *item, App *app)
{
    (void)item;
    if (!confirm_discard(app))
        return;
    GtkWidget *d = gtk_file_chooser_dialog_new("Open", GTK_WINDOW(app->window),
                                               GTK_FILE_CHOOSER_ACTION_OPEN,
                                               "_Cancel", GTK_RESPONSE_CANCEL,
                                               "_Open", GTK_RESPONSE_ACCEPT, NULL);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
        load_file(app, path);
        g_free(path);
    }
    gtk_widget_destroy(d);
}

static void on_save(GtkMenuItem *item, App *app)    { (void)item; do_save(app); }
static void on_save_as(GtkMenuItem *item, App *app) { (void)item; do_save_as(app); }

static void on_quit(GtkMenuItem *item, App *app)
{
    (void)item;
    if (confirm_discard(app))
        gtk_widget_destroy(app->window);
}

static gboolean on_window_delete(GtkWidget *w, GdkEvent *e, App *app)
{
    (void)w; (void)e;
    return !confirm_discard(app);
}

static void on_cut(GtkMenuItem *item, App *app)
{
    (void)item;
    gtk_text_buffer_cut_clipboard(app->buffer,
                                  gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), TRUE);
}

static void on_copy(GtkMenuItem *item, App *app)
{
    (void)item;
    gtk_text_buffer_copy_clipboard(app->buffer, gtk_clipboard_get(GDK_SELECTION_CLIPBOARD));
}

static void on_paste(GtkMenuItem *item, App *app)
{
    (void)item;
    gtk_text_buffer_paste_clipboard(app->buffer,
                                    gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), NULL, TRUE);
}

static void on_delete(GtkMenuItem *item, App *app)
{
    (void)item;
    gtk_text_buffer_delete_selection(app->buffer, TRUE, TRUE);
}

static void on_select_all(GtkMenuItem *item, App *app)
{
    (void)item;
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(app->buffer, &s, &e);
    gtk_text_buffer_select_range(app->buffer, &s, &e);
}

static void on_time_date(GtkMenuItem *item, App *app)
{
    (void)item;
    GDateTime *now = g_date_time_new_now_local();
    gchar *s = g_date_time_format(now, "%H:%M %d/%m/%Y");
    gtk_text_buffer_insert_at_cursor(app->buffer, s, -1);
    g_free(s);
    g_date_time_unref(now);
}

static gboolean prompt(App *app, const gchar *title,
                       const gchar *label1, gchar **value1,
                       const gchar *label2, gchar **value2)
{
    GtkWidget *d = gtk_dialog_new_with_buttons(title, GTK_WINDOW(app->window),
                                               GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                               "_Cancel", GTK_RESPONSE_CANCEL,
                                               "_OK", GTK_RESPONSE_OK, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 10);

    GtkWidget *e1 = gtk_entry_new(), *e2 = NULL;
    gtk_entry_set_activates_default(GTK_ENTRY(e1), TRUE);
    gtk_widget_set_hexpand(e1, TRUE);
    if (*value1)
        gtk_entry_set_text(GTK_ENTRY(e1), *value1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(label1), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), e1, 1, 0, 1, 1);

    if (label2) {
        e2 = gtk_entry_new();
        gtk_entry_set_activates_default(GTK_ENTRY(e2), TRUE);
        if (*value2)
            gtk_entry_set_text(GTK_ENTRY(e2), *value2);
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new(label2), 0, 1, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), e2, 1, 1, 1, 1);
    }

    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(d))), grid);
    gtk_window_set_default_size(GTK_WINDOW(d), 360, -1);
    gtk_widget_show_all(d);

    gboolean ok = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK;
    if (ok) {
        g_free(*value1);
        *value1 = g_strdup(gtk_entry_get_text(GTK_ENTRY(e1)));
        if (e2) {
            g_free(*value2);
            *value2 = g_strdup(gtk_entry_get_text(GTK_ENTRY(e2)));
        }
    }
    gtk_widget_destroy(d);
    return ok;
}

static const GtkTextSearchFlags SEARCH_FLAGS =
    GTK_TEXT_SEARCH_CASE_INSENSITIVE | GTK_TEXT_SEARCH_TEXT_ONLY;

static void find_next(App *app)
{
    if (!app->last_find || !*app->last_find)
        return;

    GtkTextIter from, sel_s, sel_e, ms, me;
    if (gtk_text_buffer_get_selection_bounds(app->buffer, &sel_s, &sel_e))
        from = sel_e;
    else
        gtk_text_buffer_get_iter_at_mark(app->buffer, &from, gtk_text_buffer_get_insert(app->buffer));

    if (!gtk_text_iter_forward_search(&from, app->last_find, SEARCH_FLAGS, &ms, &me, NULL)) {
        gtk_text_buffer_get_start_iter(app->buffer, &from);
        if (!gtk_text_iter_forward_search(&from, app->last_find, SEARCH_FLAGS, &ms, &me, NULL)) {
            gchar *msg = g_strdup_printf("Cannot find \"%s\"", app->last_find);
            gtk_label_set_text(GTK_LABEL(app->status), msg);
            g_free(msg);
            return;
        }
    }
    gtk_text_buffer_select_range(app->buffer, &ms, &me);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(app->textview),
                                       gtk_text_buffer_get_insert(app->buffer));
}

static void on_find(GtkMenuItem *item, App *app)
{
    (void)item;
    GtkTextIter s, e;
    if (gtk_text_buffer_get_selection_bounds(app->buffer, &s, &e)) {
        g_free(app->last_find);
        app->last_find = gtk_text_buffer_get_text(app->buffer, &s, &e, FALSE);
    }
    if (prompt(app, "Find", "Find what:", &app->last_find, NULL, NULL))
        find_next(app);
}

static void on_find_next(GtkMenuItem *item, App *app)
{
    if (!app->last_find || !*app->last_find)
        on_find(item, app);
    else
        find_next(app);
}

static void on_replace(GtkMenuItem *item, App *app)
{
    (void)item;
    if (!prompt(app, "Replace All", "Find what:", &app->last_find,
                "Replace with:", &app->last_replace))
        return;
    if (!app->last_find || !*app->last_find)
        return;

    GtkTextIter it, ms, me;
    gint count = 0;
    gtk_text_buffer_begin_user_action(app->buffer);
    gtk_text_buffer_get_start_iter(app->buffer, &it);
    while (gtk_text_iter_forward_search(&it, app->last_find, SEARCH_FLAGS, &ms, &me, NULL)) {
        gtk_text_buffer_delete(app->buffer, &ms, &me);
        gtk_text_buffer_insert(app->buffer, &ms, app->last_replace ? app->last_replace : "", -1);
        it = ms;
        count++;
    }
    gtk_text_buffer_end_user_action(app->buffer);

    gchar *msg = g_strdup_printf("Replaced %d occurrence%s", count, count == 1 ? "" : "s");
    gtk_label_set_text(GTK_LABEL(app->status), msg);
    g_free(msg);
}

static void on_goto(GtkMenuItem *item, App *app)
{
    (void)item;
    gchar *value = NULL;
    if (prompt(app, "Go To Line", "Line number:", &value, NULL, NULL) && value) {
        gint line = atoi(value);
        gint total = gtk_text_buffer_get_line_count(app->buffer);
        if (line < 1) line = 1;
        if (line > total) line = total;
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_line(app->buffer, &it, line - 1);
        gtk_text_buffer_place_cursor(app->buffer, &it);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(app->textview),
                                           gtk_text_buffer_get_insert(app->buffer));
    }
    g_free(value);
}

static void on_word_wrap(GtkCheckMenuItem *item, App *app)
{
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app->textview),
                                gtk_check_menu_item_get_active(item) ? GTK_WRAP_WORD_CHAR
                                                                     : GTK_WRAP_NONE);
}

static void apply_font(App *app, const gchar *font)
{
    PangoFontDescription *desc = pango_font_description_from_string(font);
    const gchar *family = pango_font_description_get_family(desc);
    gint size = pango_font_description_get_size(desc) / PANGO_SCALE;
    if (size <= 0) size = 11;

    gchar *css = g_strdup_printf(
        "textview { font-family: \"%s\"; font-size: %dpt; font-weight: %d; font-style: %s; }",
        family ? family : "Monospace", size,
        (int)pango_font_description_get_weight(desc),
        pango_font_description_get_style(desc) == PANGO_STYLE_ITALIC ? "italic" : "normal");
    gtk_css_provider_load_from_data(app->css, css, -1, NULL);
    g_free(css);
    pango_font_description_free(desc);

    g_free(app->font);
    app->font = g_strdup(font);
}

static void on_font(GtkMenuItem *item, App *app)
{
    (void)item;
    GtkWidget *d = gtk_font_chooser_dialog_new("Font", GTK_WINDOW(app->window));
    gtk_font_chooser_set_font(GTK_FONT_CHOOSER(d), app->font);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        gchar *font = gtk_font_chooser_get_font(GTK_FONT_CHOOSER(d));
        if (font)
            apply_font(app, font);
        g_free(font);
    }
    gtk_widget_destroy(d);
}

static void on_about(GtkMenuItem *item, App *app)
{
    (void)item;
    gtk_show_about_dialog(GTK_WINDOW(app->window),
                          "program-name", APP_NAME,
                          "version", "1.0",
                          "comments", "A simple text editor written in C with GTK 3.",
                          "logo-icon-name", "accessories-text-editor",
                          NULL);
}

static void on_modified_changed(GtkTextBuffer *buf, App *app) { (void)buf; update_title(app); }
static void on_changed(GtkTextBuffer *buf, App *app)          { (void)buf; update_status(app); }

static void on_mark_set(GtkTextBuffer *buf, GtkTextIter *it, GtkTextMark *mark, App *app)
{
    (void)it;
    if (mark == gtk_text_buffer_get_insert(buf))
        update_status(app);
}

static void rainbow_color(gint i, GdkRGBA *c)
{
    gdouble r, g, b;
    gtk_hsv_to_rgb((gdouble)i / RAINBOW_N, 0.85, 0.95, &r, &g, &b);
    c->red = r; c->green = g; c->blue = b; c->alpha = 1.0;
}

static void create_rainbow_tags(App *app)
{
    for (gint i = 0; i < RAINBOW_N; i++) {
        GdkRGBA c;
        gchar name[32];
        rainbow_color(i, &c);
        g_snprintf(name, sizeof name, "rainbow%d", i);
        app->rainbow_tags[i] = gtk_text_buffer_create_tag(app->buffer, name,
                                                          "foreground-rgba", &c, NULL);
    }
}

static void rainbow_paint(App *app, gint first_line, gint last_line)
{
    GtkTextIter s, e;
    gboolean was_modified = gtk_text_buffer_get_modified(app->buffer);

    gtk_text_buffer_get_iter_at_line(app->buffer, &s, first_line);
    gtk_text_buffer_get_iter_at_line(app->buffer, &e, last_line);
    if (!gtk_text_iter_ends_line(&e))
        gtk_text_iter_forward_to_line_end(&e);

    for (gint i = 0; i < RAINBOW_N; i++)
        gtk_text_buffer_remove_tag(app->buffer, app->rainbow_tags[i], &s, &e);

    if (app->rainbow) {
        GtkTextIter it = s, next;
        gint line = first_line, col = 0;
        while (gtk_text_iter_compare(&it, &e) < 0) {
            gunichar ch = gtk_text_iter_get_char(&it);
            next = it;
            gtk_text_iter_forward_char(&next);
            if (ch == '\n') {
                line++;
                col = 0;
            } else {
                if (!g_unichar_isspace(ch))
                    gtk_text_buffer_apply_tag(app->buffer,
                                              app->rainbow_tags[(line * 2 + col) % RAINBOW_N],
                                              &it, &next);
                col++;
            }
            it = next;
        }
    }

    if (!was_modified)
        gtk_text_buffer_set_modified(app->buffer, FALSE);
}

static void rainbow_paint_all(App *app)
{
    rainbow_paint(app, 0, gtk_text_buffer_get_line_count(app->buffer) - 1);
}

static void rainbow_update(App *app, gint first, gint last)
{
    gint count = gtk_text_buffer_get_line_count(app->buffer);
    gboolean lines_shifted = count != app->line_count;
    app->line_count = count;

    if (app->rainbow && lines_shifted)
        last = count - 1;
    rainbow_paint(app, first, last);
}

static void on_insert_text_after(GtkTextBuffer *buf, GtkTextIter *loc, gchar *text, gint len, App *app)
{
    (void)buf;
    GtkTextIter start = *loc;
    gtk_text_iter_backward_chars(&start, (gint)g_utf8_strlen(text, len));
    rainbow_update(app, gtk_text_iter_get_line(&start), gtk_text_iter_get_line(loc));
}

static void on_delete_range_after(GtkTextBuffer *buf, GtkTextIter *start, GtkTextIter *end, App *app)
{
    (void)buf; (void)end;
    gint line = gtk_text_iter_get_line(start);
    rainbow_update(app, line, line);
}

static gchar *settings_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "notepad", "settings.ini", NULL);
}

static void save_settings(App *app)
{
    gchar *path = settings_path();
    gchar *dir = g_path_get_dirname(path);
    GKeyFile *kf = g_key_file_new();

    g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_boolean(kf, "rainbow", "remember", app->rainbow_persist);
    g_key_file_set_boolean(kf, "rainbow", "enabled", app->rainbow_persist && app->rainbow);
    g_mkdir_with_parents(dir, 0755);
    g_key_file_save_to_file(kf, path, NULL);

    g_key_file_free(kf);
    g_free(dir);
    g_free(path);
}

static void load_settings(App *app, gboolean *rainbow_on)
{
    gchar *path = settings_path();
    GKeyFile *kf = g_key_file_new();
    *rainbow_on = FALSE;
    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        app->rainbow_persist = g_key_file_get_boolean(kf, "rainbow", "remember", NULL);
        *rainbow_on = app->rainbow_persist &&
                      g_key_file_get_boolean(kf, "rainbow", "enabled", NULL);
    }
    g_key_file_free(kf);
    g_free(path);
}

static void set_rainbow(App *app, gboolean on)
{
    if (app->rainbow == on)
        return;
    app->rainbow = on;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->rainbow_button), on);
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->rainbow_menu), on);
    rainbow_paint_all(app);
    if (app->rainbow_persist)
        save_settings(app);
}

static void set_persist(App *app, gboolean on)
{
    if (app->rainbow_persist == on)
        return;
    app->rainbow_persist = on;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->persist_check), on);
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->persist_menu), on);
    save_settings(app);
}

static void on_rainbow_button(GtkToggleButton *b, App *app)  { set_rainbow(app, gtk_toggle_button_get_active(b)); }
static void on_rainbow_menu(GtkCheckMenuItem *m, App *app)   { set_rainbow(app, gtk_check_menu_item_get_active(m)); }
static void on_persist_check(GtkToggleButton *b, App *app)   { set_persist(app, gtk_toggle_button_get_active(b)); }
static void on_persist_menu(GtkCheckMenuItem *m, App *app)   { set_persist(app, gtk_check_menu_item_get_active(m)); }

static GtkWidget *make_rainbow_button(void)
{
    const gchar *word = "Rainbow";
    GString *markup = g_string_new("<b>");
    gint n = (gint)strlen(word);
    for (gint i = 0; i < n; i++) {
        GdkRGBA c;
        rainbow_color(i * RAINBOW_N / n, &c);
        g_string_append_printf(markup, "<span foreground='#%02x%02x%02x'>%c</span>",
                               (int)(c.red * 255), (int)(c.green * 255), (int)(c.blue * 255),
                               word[i]);
    }
    g_string_append(markup, "</b>");

    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label), markup->str);
    g_string_free(markup, TRUE);

    GtkWidget *button = gtk_toggle_button_new();
    gtk_container_add(GTK_CONTAINER(button), label);
    gtk_widget_set_focus_on_click(button, FALSE);
    gtk_widget_set_tooltip_text(button, "Turn rainbow text on or off (Ctrl+R)");
    return button;
}

static GtkWidget *add_item(GtkWidget *menu, const gchar *label, GCallback cb, App *app,
                           GtkAccelGroup *accel, guint key, GdkModifierType mods)
{
    GtkWidget *item = gtk_menu_item_new_with_mnemonic(label);
    if (cb)
        g_signal_connect(item, "activate", cb, app);
    if (key)
        gtk_widget_add_accelerator(item, "activate", accel, key, mods, GTK_ACCEL_VISIBLE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    return item;
}

static GtkWidget *add_menu(GtkWidget *bar, const gchar *label)
{
    GtkWidget *top = gtk_menu_item_new_with_mnemonic(label);
    GtkWidget *menu = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), menu);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);
    return menu;
}

static void add_separator(GtkWidget *menu)
{
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
}

static GtkWidget *build_menubar(App *app, GtkAccelGroup *ag)
{
    const GdkModifierType C  = GDK_CONTROL_MASK;
    const GdkModifierType CS = GDK_CONTROL_MASK | GDK_SHIFT_MASK;
    GtkWidget *bar = gtk_menu_bar_new();

    GtkWidget *file = add_menu(bar, "_File");
    add_item(file, "_New",        G_CALLBACK(on_new),     app, ag, GDK_KEY_n, C);
    add_item(file, "_Open...",    G_CALLBACK(on_open),    app, ag, GDK_KEY_o, C);
    add_item(file, "_Save",       G_CALLBACK(on_save),    app, ag, GDK_KEY_s, C);
    add_item(file, "Save _As...", G_CALLBACK(on_save_as), app, ag, GDK_KEY_s, CS);
    add_separator(file);
    add_item(file, "_Quit",       G_CALLBACK(on_quit),    app, ag, GDK_KEY_q, C);

    GtkWidget *edit = add_menu(bar, "_Edit");
    add_item(edit, "_Undo",       G_CALLBACK(on_undo),       app, ag, GDK_KEY_z, C);
    add_item(edit, "_Redo",       G_CALLBACK(on_redo),       app, ag, GDK_KEY_y, C);
    add_separator(edit);
    add_item(edit, "Cu_t",        G_CALLBACK(on_cut),        app, ag, GDK_KEY_x, C);
    add_item(edit, "_Copy",       G_CALLBACK(on_copy),       app, ag, GDK_KEY_c, C);
    add_item(edit, "_Paste",      G_CALLBACK(on_paste),      app, ag, GDK_KEY_v, C);
    add_item(edit, "De_lete",     G_CALLBACK(on_delete),     app, ag, 0, 0);
    add_separator(edit);
    add_item(edit, "_Find...",    G_CALLBACK(on_find),       app, ag, GDK_KEY_f, C);
    add_item(edit, "Find _Next",  G_CALLBACK(on_find_next),  app, ag, GDK_KEY_F3, 0);
    add_item(edit, "_Replace...", G_CALLBACK(on_replace),    app, ag, GDK_KEY_h, C);
    add_item(edit, "_Go To...",   G_CALLBACK(on_goto),       app, ag, GDK_KEY_g, C);
    add_separator(edit);
    add_item(edit, "Select _All", G_CALLBACK(on_select_all), app, ag, GDK_KEY_a, C);
    add_item(edit, "Time/_Date",  G_CALLBACK(on_time_date),  app, ag, GDK_KEY_F5, 0);

    GtkWidget *format = add_menu(bar, "F_ormat");
    GtkWidget *wrap = gtk_check_menu_item_new_with_mnemonic("_Word Wrap");
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(wrap), TRUE);
    g_signal_connect(wrap, "toggled", G_CALLBACK(on_word_wrap), app);
    gtk_menu_shell_append(GTK_MENU_SHELL(format), wrap);
    add_item(format, "_Font...", G_CALLBACK(on_font), app, ag, 0, 0);
    add_separator(format);

    app->rainbow_menu = gtk_check_menu_item_new_with_mnemonic("_Rainbow Text");
    gtk_widget_add_accelerator(app->rainbow_menu, "activate", ag, GDK_KEY_r, C, GTK_ACCEL_VISIBLE);
    g_signal_connect(app->rainbow_menu, "toggled", G_CALLBACK(on_rainbow_menu), app);
    gtk_menu_shell_append(GTK_MENU_SHELL(format), app->rainbow_menu);

    app->persist_menu = gtk_check_menu_item_new_with_mnemonic("Re_member Rainbow Setting");
    g_signal_connect(app->persist_menu, "toggled", G_CALLBACK(on_persist_menu), app);
    gtk_menu_shell_append(GTK_MENU_SHELL(format), app->persist_menu);

    GtkWidget *help = add_menu(bar, "_Help");
    add_item(help, "_About", G_CALLBACK(on_about), app, ag, 0, 0);

    return bar;
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);

    App *app = g_new0(App, 1);
    app->undo = g_ptr_array_new_with_free_func(action_free);
    app->redo = g_ptr_array_new_with_free_func(action_free);
    app->recording = TRUE;

    app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(app->window), 800, 600);
    gtk_window_set_icon_name(GTK_WINDOW(app->window), "accessories-text-editor");
    g_signal_connect(app->window, "delete-event", G_CALLBACK(on_window_delete), app);
    g_signal_connect(app->window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkAccelGroup *ag = gtk_accel_group_new();
    gtk_window_add_accel_group(GTK_WINDOW(app->window), ag);

    app->textview = gtk_text_view_new();
    app->buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->textview));
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app->textview), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(app->textview), 6);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(app->textview), 6);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(app->textview), 4);

    app->css = gtk_css_provider_new();
    gtk_style_context_add_provider(gtk_widget_get_style_context(app->textview),
                                   GTK_STYLE_PROVIDER(app->css),
                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    apply_font(app, DEFAULT_FONT);

    create_rainbow_tags(app);
    app->line_count = 1;

    g_signal_connect(app->buffer, "insert-text",      G_CALLBACK(on_insert_text),      app);
    g_signal_connect(app->buffer, "delete-range",     G_CALLBACK(on_delete_range),     app);
    g_signal_connect_after(app->buffer, "insert-text",  G_CALLBACK(on_insert_text_after),  app);
    g_signal_connect_after(app->buffer, "delete-range", G_CALLBACK(on_delete_range_after), app);
    g_signal_connect(app->buffer, "modified-changed", G_CALLBACK(on_modified_changed), app);
    g_signal_connect(app->buffer, "changed",          G_CALLBACK(on_changed),          app);
    g_signal_connect(app->buffer, "mark-set",         G_CALLBACK(on_mark_set),         app);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(scroll), app->textview);
    gtk_widget_set_vexpand(scroll, TRUE);

    app->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(app->status), 0.0f);
    gtk_widget_set_margin_start(app->status, 8);
    gtk_widget_set_margin_top(app->status, 3);
    gtk_widget_set_margin_bottom(app->status, 3);

    app->persist_check = gtk_check_button_new_with_label("Remember");
    gtk_widget_set_focus_on_click(app->persist_check, FALSE);
    gtk_widget_set_tooltip_text(app->persist_check,
                                "Keep rainbow mode on or off the next time you open Notepad");
    app->rainbow_button = make_rainbow_button();

    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_end(bottom, 6);
    gtk_widget_set_margin_top(bottom, 2);
    gtk_widget_set_margin_bottom(bottom, 2);
    gtk_box_pack_start(GTK_BOX(bottom), app->status, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(bottom), app->rainbow_button, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bottom), app->persist_check, FALSE, FALSE, 0);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(vbox), build_menubar(app, ag), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), scroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), bottom, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(app->window), vbox);

    g_signal_connect(app->rainbow_button, "toggled", G_CALLBACK(on_rainbow_button), app);
    g_signal_connect(app->persist_check, "toggled", G_CALLBACK(on_persist_check), app);

    gboolean rainbow_on;
    load_settings(app, &rainbow_on);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->persist_check), app->rainbow_persist);
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->persist_menu), app->rainbow_persist);
    set_rainbow(app, rainbow_on);

    if (argc > 1)
        load_file(app, argv[1]);
    update_title(app);
    update_status(app);

    gtk_widget_show_all(app->window);
    gtk_widget_grab_focus(app->textview);
    gtk_main();

    g_ptr_array_free(app->undo, TRUE);
    g_ptr_array_free(app->redo, TRUE);
    g_object_unref(app->css);
    g_free(app->filename);
    g_free(app->font);
    g_free(app->last_find);
    g_free(app->last_replace);
    g_free(app);
    return 0;
}
