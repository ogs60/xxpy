//! C-ABI 导出接口，供 macOS (Swift)、Android (JNI)、Windows 10 (TSF C++) 与 Ubuntu (Fcitx5 C++) 统一调用

use std::ffi::{CStr, CString};
use std::os::raw::c_char;

use crate::engine::{InputState, KeyEvent, PinyinEngine};

/// 与 `core/include/xiaoxiong.h` 对齐的按键类型常量
pub const XX_KEY_CHAR: u32 = 1;
pub const XX_KEY_BACKSPACE: u32 = 2;
pub const XX_KEY_SPACE: u32 = 3;
pub const XX_KEY_ENTER: u32 = 4;
pub const XX_KEY_ESCAPE: u32 = 5;
pub const XX_KEY_PAGE_UP: u32 = 6;
pub const XX_KEY_PAGE_DOWN: u32 = 7;
pub const XX_KEY_SELECT_PREV: u32 = 8;
pub const XX_KEY_SELECT_NEXT: u32 = 9;
pub const XX_KEY_TOGGLE_ENGLISH: u32 = 10;
pub const XX_KEY_SELECT_ASSOC: u32 = 11;

/// 与 `core/include/xiaoxiong.h` 对齐的双拼方案常量
pub const XX_SHUANGPIN_FULL: u32 = 0;
pub const XX_SHUANGPIN_SOGOU: u32 = 1;

/// 创建输入法引擎实例，调用方需使用 `xx_engine_free` 释放
#[no_mangle]
pub extern "C" fn xx_engine_new() -> *mut PinyinEngine {
    Box::into_raw(Box::new(PinyinEngine::new()))
}

/// 创建仅含内置基础词库的干净引擎实例（不自动探测工作目录和环境变量），调用方需使用 `xx_engine_free` 释放
#[no_mangle]
pub extern "C" fn xx_engine_new_empty() -> *mut PinyinEngine {
    Box::into_raw(Box::new(PinyinEngine::new_empty()))
}

/// 销毁输入法引擎实例
///
/// # Safety
/// `engine` 必须是由 `xx_engine_new` 返回的有效指针或 null。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_free(engine: *mut PinyinEngine) {
    if !engine.is_null() {
        drop(Box::from_raw(engine));
    }
}

/// 从外部 TSV 文件追加加载词库，返回加载词条数（失败返回 -1）
///
/// # Safety
/// `engine` 必须有效，`path` 必须是以 `\0` 结尾的合法 UTF-8 字符串。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_load_dict(
    engine: *mut PinyinEngine,
    path: *const c_char,
) -> i32 {
    if engine.is_null() || path.is_null() {
        return -1;
    }
    let engine = &mut *engine;
    let Ok(path_str) = CStr::from_ptr(path).to_str() else {
        return -1;
    };
    match engine.dictionary_mut().load_tsv_file(path_str) {
        Ok(n) => n as i32,
        Err(_) => -1,
    }
}

/// 设置并加载持久化用户历史词库文件路径，成功返回 0，失败返回 -1
///
/// # Safety
/// `engine` 必须有效，`path` 必须是以 `\0` 结尾的合法 UTF-8 字符串。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_set_user_dict(
    engine: *mut PinyinEngine,
    path: *const c_char,
) -> i32 {
    if engine.is_null() || path.is_null() {
        return -1;
    }
    let engine = &mut *engine;
    let Ok(path_str) = CStr::from_ptr(path).to_str() else {
        return -1;
    };
    engine.set_user_dict_path(std::path::PathBuf::from(path_str));
    0
}

/// 重置当前未上屏输入状态
///
/// # Safety
/// `engine` 必须有效或 null。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_reset(engine: *mut PinyinEngine) {
    if !engine.is_null() {
        (*engine).reset();
    }
}

fn decode_key_event(key_kind: u32, codepoint: u32) -> Option<KeyEvent> {
    match key_kind {
        XX_KEY_CHAR => char::from_u32(codepoint).map(KeyEvent::Char),
        XX_KEY_BACKSPACE => Some(KeyEvent::Backspace),
        XX_KEY_SPACE => Some(KeyEvent::Space),
        XX_KEY_ENTER => Some(KeyEvent::Enter),
        XX_KEY_ESCAPE => Some(KeyEvent::Escape),
        XX_KEY_PAGE_UP => Some(KeyEvent::PageUp),
        XX_KEY_PAGE_DOWN => Some(KeyEvent::PageDown),
        XX_KEY_SELECT_PREV => Some(KeyEvent::SelectPrev),
        XX_KEY_SELECT_NEXT => Some(KeyEvent::SelectNext),
        XX_KEY_TOGGLE_ENGLISH => Some(KeyEvent::ToggleEnglish),
        XX_KEY_SELECT_ASSOC => Some(KeyEvent::SelectAssociation(codepoint as usize)),
        _ => None,
    }
}

/// 只读预判当前状态是否会消费该按键（返回 1 表示消费，0 表示透传）
///
/// # Safety
/// `engine` 必须是由 `xx_engine_new` / `xx_engine_new_empty` 返回的有效指针或 null。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_will_consume_key(
    engine: *const PinyinEngine,
    key_kind: u32,
    codepoint: u32,
) -> u8 {
    if engine.is_null() {
        return 0;
    }
    match decode_key_event(key_kind, codepoint) {
        Some(ref event) if (*engine).will_consume_key(event) => 1,
        _ => 0,
    }
}

/// 处理按键事件，返回 UTF-8 JSON 字符串（需调用 `xx_string_free` 释放）
///
/// # Safety
/// `engine` 必须有效。当 `key_kind == XX_KEY_CHAR` 时，`codepoint` 为 Unicode 标量值。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_process_key(
    engine: *mut PinyinEngine,
    key_kind: u32,
    codepoint: u32,
) -> *mut c_char {
    if engine.is_null() {
        return std::ptr::null_mut();
    }
    let engine = &mut *engine;
    let Some(event) = decode_key_event(key_kind, codepoint) else {
        return state_to_c_json(&engine.state());
    };

    let state = engine.process_key(event);
    state_to_c_json(&state)
}

/// 获取当前只读状态 JSON（需调用 `xx_string_free` 释放）
///
/// # Safety
/// `engine` 必须有效。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_state_json(engine: *mut PinyinEngine) -> *mut c_char {
    if engine.is_null() {
        return std::ptr::null_mut();
    }
    let state = (*engine).state();
    state_to_c_json(&state)
}

/// 设置每页返回的候选词数量（移动端横向滚动候选栏可调大，如 30）
///
/// # Safety
/// `engine` 必须有效。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_set_page_size(engine: *mut PinyinEngine, page_size: u32) {
    if !engine.is_null() {
        (*engine).set_page_size(page_size as usize);
    }
}

/// 按当前页内索引（0-based）直接选词并返回状态 JSON（需调用 `xx_string_free` 释放）
///
/// # Safety
/// `engine` 必须有效。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_select_candidate(
    engine: *mut PinyinEngine,
    index: u32,
) -> *mut c_char {
    if engine.is_null() {
        return std::ptr::null_mut();
    }
    let state = (*engine).select_candidate_in_page(index as usize);
    state_to_c_json(&state)
}

/// 设置模糊音位掩码开关
///
/// # Safety
/// `engine` 必须有效。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_set_fuzzy_flags(engine: *mut PinyinEngine, flags: u32) {
    if !engine.is_null() {
        (*engine).set_fuzzy_config(crate::pinyin::FuzzyConfig::from_flags(flags));
    }
}

/// 设置全拼/小熊双拼方案（0=全拼, 1=小熊双拼）
///
/// # Safety
/// `engine` 必须有效。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_set_shuangpin(engine: *mut PinyinEngine, scheme: u32) {
    if !engine.is_null() {
        (*engine).set_shuangpin_scheme(crate::pinyin::ShuangpinScheme::from_u32(scheme));
    }
}

/// 获取当前全拼/双拼方案编号
///
/// # Safety
/// `engine` 必须有效或 null。
#[no_mangle]
pub unsafe extern "C" fn xx_engine_get_shuangpin(engine: *const PinyinEngine) -> u32 {
    if engine.is_null() {
        return XX_SHUANGPIN_FULL;
    }
    (*engine).shuangpin_scheme().to_u32()
}

/// 释放由本库返回的 C 字符串
///
/// # Safety
/// `s` 必须是由本库分配返回的字符串指针或 null。
#[no_mangle]
pub unsafe extern "C" fn xx_string_free(s: *mut c_char) {
    if !s.is_null() {
        drop(CString::from_raw(s));
    }
}

fn state_to_c_json(state: &InputState) -> *mut c_char {
    let json = serialize_state_json(state);
    CString::new(json)
        .map(CString::into_raw)
        .unwrap_or(std::ptr::null_mut())
}

pub fn serialize_state_json(state: &InputState) -> String {
    let mut out = String::with_capacity(256);
    out.push('{');
    out.push_str(&format!("\"chinese_mode\":{},", state.chinese_mode));
    out.push_str(&format!("\"handled\":{},", state.handled));
    out.push_str("\"raw_input\":");
    push_json_str(&mut out, &state.raw_input);
    out.push_str(",\"preedit\":");
    push_json_str(&mut out, &state.preedit);
    out.push_str(&format!(",\"highlighted_index\":{},", state.highlighted_index));
    out.push_str(&format!("\"page\":{},", state.page));
    out.push_str(&format!("\"total_pages\":{},", state.total_pages));
    out.push_str(&format!("\"total_candidates\":{},", state.total_candidates));
    out.push_str("\"committed_text\":");
    match &state.committed_text {
        Some(t) => push_json_str(&mut out, t),
        None => out.push_str("null"),
    }
    out.push_str(",\"candidates\":[");
    push_candidate_array(&mut out, &state.candidates);
    out.push_str("],\"associations\":[");
    push_candidate_array(&mut out, &state.associations);
    out.push_str("]}");
    out
}

fn push_candidate_array(out: &mut String, items: &[crate::engine::Candidate]) {
    for (idx, c) in items.iter().enumerate() {
        if idx > 0 {
            out.push(',');
        }
        out.push_str("{\"text\":");
        push_json_str(out, &c.text);
        out.push_str(",\"pinyin\":");
        push_json_str(out, &c.pinyin);
        out.push_str(",\"annotation\":");
        push_json_str(out, &c.annotation);
        out.push('}');
    }
}

fn push_json_str(out: &mut String, s: &str) {
    out.push('"');
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                out.push_str(&format!("\\u{:04x}", c as u32));
            }
            c => out.push(c),
        }
    }
    out.push('"');
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ffi_roundtrip_works() {
        unsafe {
            let engine = xx_engine_new();
            assert!(!engine.is_null());

            for ch in "nihao".chars() {
                let ptr = xx_engine_process_key(engine, XX_KEY_CHAR, ch as u32);
                assert!(!ptr.is_null());
                xx_string_free(ptr);
            }

            let commit_ptr = xx_engine_process_key(engine, XX_KEY_SPACE, 0);
            let json = CStr::from_ptr(commit_ptr).to_str().unwrap().to_string();
            xx_string_free(commit_ptr);
            assert!(json.contains("\"committed_text\":\"你好\""));

            // 验证全词库下的混输/模糊音/纠错/长句
            for (input, expected) in [
                ("woyongpythonxiedaima", "我用Python写代码"),
                ("sijian", "时间"),
                ("beijnig", "北京"),
                ("jintiantianqizhenhao", "今天天气真好"),
            ] {
                xx_engine_reset(engine);
                for ch in input.chars() {
                    let ptr = xx_engine_process_key(engine, XX_KEY_CHAR, ch as u32);
                    xx_string_free(ptr);
                }
                let st_ptr = xx_engine_state_json(engine);
                let st_json = CStr::from_ptr(st_ptr).to_str().unwrap().to_string();
                xx_string_free(st_ptr);
                assert!(
                    st_json.contains(expected),
                    "expected `{expected}` for `{input}`, got: {st_json}"
                );
            }

            // 验证模糊音与双拼方案切换接口可安全调用
            xx_engine_set_fuzzy_flags(engine, 0);
            xx_engine_set_shuangpin(engine, XX_SHUANGPIN_SOGOU);
            assert_eq!(xx_engine_get_shuangpin(engine), XX_SHUANGPIN_SOGOU);
            xx_engine_set_shuangpin(engine, XX_SHUANGPIN_FULL);
            assert_eq!(xx_engine_get_shuangpin(engine), XX_SHUANGPIN_FULL);
            xx_engine_reset(engine);

            xx_engine_free(engine);

            // 验证 xx_engine_new_empty 与 xx_engine_will_consume_key
            let empty_engine = xx_engine_new_empty();
            assert!(!empty_engine.is_null());
            assert_eq!(xx_engine_will_consume_key(empty_engine, XX_KEY_SPACE, 0), 0);
            assert_eq!(xx_engine_will_consume_key(empty_engine, XX_KEY_CHAR, 'a' as u32), 1);
            assert_eq!(xx_engine_will_consume_key(empty_engine, XX_KEY_CHAR, '1' as u32), 0);
            let p = xx_engine_process_key(empty_engine, XX_KEY_CHAR, 'a' as u32);
            xx_string_free(p);
            assert_eq!(xx_engine_will_consume_key(empty_engine, XX_KEY_SPACE, 0), 1);
            assert_eq!(xx_engine_will_consume_key(empty_engine, XX_KEY_CHAR, '1' as u32), 1);
            xx_engine_free(empty_engine);
        }
    }
}
