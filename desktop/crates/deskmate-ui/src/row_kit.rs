use crate::main_window::BackendCommandCallback;
use deskmate_app::AppState;
use deskmate_ui_kit::{mono_font_family, segment_bar, segment_option, Palette};
use gpui::{
    div, prelude::*, px, App, Div, Entity, FontWeight, IntoElement, SharedString, Window,
};
use std::rc::Rc;

pub(crate) fn row_title(p: &Palette, text: impl Into<SharedString>) -> Div {
    div()
        .text_size(px(13.0))
        .font_weight(FontWeight::MEDIUM)
        .text_color(p.text)
        .child(text.into())
}

pub(crate) fn row_sub(p: &Palette, text: impl Into<SharedString>) -> Div {
    div()
        .text_size(px(11.5))
        .text_color(p.text3)
        .child(text.into())
}

pub(crate) fn info_col(
    p: &Palette,
    title: impl Into<SharedString>,
    sub: impl Into<SharedString>,
) -> Div {
    div()
        .min_w_0()
        .flex()
        .flex_col()
        .gap(px(2.0))
        .child(row_title(p, title))
        .child(row_sub(p, sub))
}

/// Horizontal `px(16)` row shell; `gap <= 0.0` omits `.gap(...)` to preserve exact style calls.
pub(crate) fn row_bar(py: f32, gap: f32, wrap: bool) -> Div {
    flex_between(gap, wrap).px(px(16.0)).py(px(py))
}

pub(crate) fn flex_between(gap: f32, wrap: bool) -> Div {
    div()
        .flex()
        .items_center()
        .justify_between()
        .when(wrap, |d| d.flex_wrap())
        .when(gap > 0.0, |d| d.gap(px(gap)))
}

pub(crate) fn info_row(
    p: &Palette,
    py: f32,
    gap: f32,
    wrap: bool,
    title: impl Into<SharedString>,
    sub: impl Into<SharedString>,
    right: impl IntoElement,
) -> Div {
    row_bar(py, gap, wrap)
        .child(info_col(p, title, sub))
        .child(right)
}

/// Stacked two-line settings label row (`px(16) py(py) flex_col gap(2)`).
pub(crate) fn text_block_row(
    p: &Palette,
    py: f32,
    title: impl Into<SharedString>,
    sub: impl Into<SharedString>,
) -> Div {
    div()
        .px(px(16.0))
        .py(px(py))
        .flex()
        .flex_col()
        .gap(px(2.0))
        .child(row_title(p, title))
        .child(row_sub(p, sub))
}

pub(crate) struct SegmentItem<T> {
    pub(crate) id: SharedString,
    pub(crate) label: SharedString,
    pub(crate) value: T,
}

impl<T> SegmentItem<T> {
    pub(crate) fn new(
        id: impl Into<SharedString>,
        label: impl Into<SharedString>,
        value: T,
    ) -> Self {
        Self {
            id: id.into(),
            label: label.into(),
            value,
        }
    }
}

pub(crate) fn enum_segment_bar<T: Copy + Eq + 'static>(
    p: &Palette,
    items: impl IntoIterator<Item = SegmentItem<T>>,
    current: T,
    expand: bool,
    on_select: impl Fn(T, &mut Window, &mut App) + 'static,
) -> Div {
    let on_select = Rc::new(on_select);
    items.into_iter().fold(segment_bar(p), |bar, item| {
        let cb = Rc::clone(&on_select);
        bar.child(segment_option(
            item.id,
            p,
            item.label,
            item.value,
            current == item.value,
            expand,
            move |v, w, cx| cb(v, w, cx),
        ))
    })
}

pub(crate) fn txt_style(size: f32, weight: FontWeight, color: impl Into<gpui::Hsla>) -> Div {
    div()
        .text_size(px(size))
        .font_weight(weight)
        .text_color(color.into())
}

pub(crate) fn txt_plain_style(size: f32, color: impl Into<gpui::Hsla>) -> Div {
    div().text_size(px(size)).text_color(color.into())
}

pub(crate) fn mono_txt_style(size: f32, weight: FontWeight, color: impl Into<gpui::Hsla>) -> Div {
    div()
        .font_family(mono_font_family())
        .text_size(px(size))
        .font_weight(weight)
        .text_color(color.into())
}

pub(crate) fn mono_plain_style(size: f32, color: impl Into<gpui::Hsla>) -> Div {
    div()
        .font_family(mono_font_family())
        .text_size(px(size))
        .text_color(color.into())
}

pub(crate) fn flex_row(gap: f32) -> Div {
    div().flex().items_center().gap(px(gap))
}

pub(crate) fn flex_wrap_row(gap: f32) -> Div {
    div().flex().items_center().flex_wrap().gap(px(gap))
}

pub(crate) fn col_gap(gap: f32) -> Div {
    div().flex().flex_col().gap(px(gap))
}

pub(crate) fn min_col_gap(gap: f32) -> Div {
    div().min_w_0().flex().flex_col().gap(px(gap))
}

pub(crate) fn pill_track(p: &Palette) -> Div {
    div()
        .flex()
        .items_center()
        .gap(px(2.0))
        .p(px(2.0))
        .rounded(px(8.0))
        .bg(p.well)
}

pub(crate) fn flag_toggle_handler(
    st: Entity<AppState>,
    cmd: BackendCommandCallback,
    command: &'static str,
    json_key: &'static str,
    field: fn(&mut AppState) -> &mut bool,
    after: Option<fn(&mut AppState)>,
) -> impl Fn(&mut Window, &mut App) {
    move |_, cx| {
        st.update(cx, |s, cx| {
            let slot = field(s);
            *slot = !*slot;
            let on = *slot;
            if let Some(sync) = after {
                sync(s);
            }
            cmd(command, &format!(r#"{{"{json_key}":{on}}}"#));
            cx.notify();
        });
    }
}
