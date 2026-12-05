/* e5-uitest: LVGL smoke test. E5: ./e5-uitest   PC: make TARGET=sdl */
#include "lvapp.h"

static void clicked(lv_event_t *e)
{
	lv_obj_t *btn = lv_event_get_target_obj(e);
	lv_obj_t *lbl = lv_event_get_user_data(e);
	lv_label_set_text_fmt(lbl, "picked: %s", lv_label_get_text(lv_obj_get_child(btn, 1)));
}

int main(int argc, char **argv)
{
	lv_group_t *g;
	lv_obj_t *scr, *lbl, *list;
	static const char *items[] = { "gmenu2x", "netgui", "yaft", "fbrec", "settings", "layout", "about" };
	unsigned i;

	if (lva_init(argc, argv, &g) < 0)
		return 1;
	scr = lv_screen_active();
	lbl = lv_label_create(scr);
	lv_label_set_text(lbl, "LVGL on E5: up/down + OK, Esc quits");
	lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 4);
	list = lva_list_create(scr);
	lv_obj_set_size(list, 280, 180);
	lv_obj_align(list, LV_ALIGN_BOTTOM_MID, 0, -8);
	for (i = 0; i < sizeof items / sizeof *items; i++) {
		lv_obj_t *b = lva_list_add_button(list, LV_SYMBOL_FILE, items[i]);
		lv_obj_add_event_cb(b, clicked, LV_EVENT_CLICKED, lbl);
		lv_obj_add_event_cb(b, lva_key_cb, LV_EVENT_KEY, NULL);
	}
	lva_loop();
	return 0;
}
