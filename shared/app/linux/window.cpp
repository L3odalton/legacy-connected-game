#include "shared/app/linux/window.h"

#include <atomic>

#include <gio/gio.h>
#include <gtk/gtk.h>

#include <rex/ui/window_gtk.h>

#include "shared/app/quit_dialog.h"

namespace nhl::app {

void ResizeWindow(rex::ui::Window* window, int width, int height) {
  // The only kind of window the runtime opens on Linux. It has no menu bar here, so the picture
  // fills it.
  GtkWidget* widget = static_cast<rex::ui::GTKWindow*>(window)->window();
  if (widget) gtk_window_resize(GTK_WINDOW(widget), width, height);
}

bool SystemPrefersDark() {
  static const bool dark = [] {
    GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus) return false;
    GVariant* reply = g_dbus_connection_call_sync(
        bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Settings",
        "Read", g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"), G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE, 500, nullptr, nullptr);
    g_object_unref(bus);
    if (!reply) return false;
    // Read wraps its value in one variant more than it says.
    GVariant* value = g_variant_get_child_value(reply, 0);
    while (g_variant_is_of_type(value, G_VARIANT_TYPE_VARIANT)) {
      GVariant* inner = g_variant_get_variant(value);
      g_variant_unref(value);
      value = inner;
    }
    const bool result = g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32) && g_variant_get_uint32(value) == 1;
    g_variant_unref(value);
    g_variant_unref(reply);
    return result;
  }();
  return dark;
}

}  // namespace nhl::app

namespace nhl {
namespace {

std::atomic<bool> g_asking{false};
GtkWidget* g_dialog = nullptr;  // UI thread

void OnAnswer(GtkDialog* dialog, gint answer, gpointer) {
  GtkWindow* game = gtk_window_get_transient_for(GTK_WINDOW(dialog));
  g_dialog = nullptr;
  gtk_widget_destroy(GTK_WIDGET(dialog));
  g_asking = false;
  if (answer == GTK_RESPONSE_OK && game) gtk_window_close(game);
}

// UI thread. Not modal in the sense of gtk_dialog_run: the game goes on under it.
gboolean Ask(gpointer) {
  if (g_dialog) {
    gtk_window_present(GTK_WINDOW(g_dialog));
    return G_SOURCE_REMOVE;
  }
  GtkWindow* game = nullptr;
  GList* windows = gtk_window_list_toplevels();
  for (GList* w = windows; w; w = w->next)
    if (gtk_widget_get_visible(GTK_WIDGET(w->data)) && (!game || gtk_window_is_active(GTK_WINDOW(w->data))))
      game = GTK_WINDOW(w->data);
  g_list_free(windows);
  g_dialog = gtk_message_dialog_new(game, GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_WARNING, GTK_BUTTONS_OK_CANCEL,
                                    "Quit the game?");
  gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(g_dialog), "Any unsaved progress will be lost.");
  gtk_window_set_title(GTK_WINDOW(g_dialog), "Confirm exit");
  gtk_window_set_keep_above(GTK_WINDOW(g_dialog), TRUE);
  gtk_dialog_set_default_response(GTK_DIALOG(g_dialog), GTK_RESPONSE_CANCEL);
  g_signal_connect(g_dialog, "response", G_CALLBACK(OnAnswer), nullptr);
  gtk_widget_show_all(g_dialog);
  gtk_window_present(GTK_WINDOW(g_dialog));
  return G_SOURCE_REMOVE;
}

}  // namespace

bool QuitAsking() { return g_asking; }
void RequestQuit() {
  g_asking = true;
  g_idle_add(Ask, nullptr);
}

}  // namespace nhl
