/* host_text.c - pass-through host UI string lookup.  See host_text.h. */
#include "host_text.h"

const char *host_text(const char *key, const char *english)
{
    (void)key;
    return english ? english : "";
}

const char *host_text_field_note(const HwTextField *f)
{
    switch (f->note) {
        case HW_FIELD_NOTE_REJECTED:
            return f->ascii_only ?
                host_text("field.rejected_ascii",
                          "Left out characters this field cannot hold "
                          "(plain ASCII, one line)") :
                host_text("field.rejected",
                          "Left out line breaks or unsupported characters");
        case HW_FIELD_NOTE_FULL:
            return host_text("field.full", "Field is full; the rest was cut off");
        case HW_FIELD_NOTE_CLIP_EMPTY:
            return host_text("field.clip_empty", "No text on the clipboard");
        case HW_FIELD_NOTE_CLIP_FAILED:
            return host_text("field.clip_failed", "Clipboard is not available");
        default:
            return "";
    }
}
