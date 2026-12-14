//! 引擎辅助功能：日期时间快捷输入、中文标点映射、`v` 模式（菜单/表达式计算）、
//! URL/邮箱直通模式，以及默认用户词库路径探测。
//! 这些函数由 `engine.rs` 的 `PinyinEngine` 调用，本身不持有引擎状态。

use std::collections::HashSet;
use std::path::PathBuf;

use crate::engine::Candidate;

pub(crate) fn datetime_candidates(letters: &str) -> Vec<Candidate> {
    if !matches!(letters, "rq" | "riqi" | "sj" | "shijian" | "xq" | "xingqi") {
        return Vec::new();
    }
    let Some((year, month, day, hour, minute, second, wday)) = local_datetime() else {
        return Vec::new();
    };
    let mut out = Vec::new();
    match letters {
        "rq" | "riqi" => {
            out.push(Candidate {
                text: format!("{year}年{month}月{day}日"),
                pinyin: String::new(),
                annotation: "日期".to_string(),
            });
            out.push(Candidate {
                text: format!("{year:04}-{month:02}-{day:02}"),
                pinyin: String::new(),
                annotation: "日期".to_string(),
            });
        }
        "sj" | "shijian" => {
            out.push(Candidate {
                text: format!("{hour:02}:{minute:02}"),
                pinyin: String::new(),
                annotation: "时间".to_string(),
            });
            out.push(Candidate {
                text: format!("{hour:02}:{minute:02}:{second:02}"),
                pinyin: String::new(),
                annotation: "时间".to_string(),
            });
        }
        "xq" | "xingqi" => {
            const WEEKDAYS: [&str; 7] = [
                "星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六",
            ];
            let label = WEEKDAYS.get(wday as usize).copied().unwrap_or("星期日");
            out.push(Candidate {
                text: label.to_string(),
                pinyin: String::new(),
                annotation: "星期".to_string(),
            });
        }
        _ => {}
    }
    out
}

#[cfg(unix)]
fn local_datetime() -> Option<(i32, u32, u32, u32, u32, u32, u32)> {
    use std::os::raw::{c_int, c_long};
    #[repr(C)]
    struct Tm {
        tm_sec: c_int,
        tm_min: c_int,
        tm_hour: c_int,
        tm_mday: c_int,
        tm_mon: c_int,
        tm_year: c_int,
        tm_wday: c_int,
        tm_yday: c_int,
        tm_isdst: c_int,
        _pad: [usize; 4],
    }
    extern "C" {
        fn time(tloc: *mut c_long) -> c_long;
        fn localtime_r(timep: *const c_long, result: *mut Tm) -> *mut Tm;
    }
    let mut now: c_long = 0;
    let mut tm = Tm {
        tm_sec: 0,
        tm_min: 0,
        tm_hour: 0,
        tm_mday: 0,
        tm_mon: 0,
        tm_year: 0,
        tm_wday: 0,
        tm_yday: 0,
        tm_isdst: 0,
        _pad: [0; 4],
    };
    unsafe {
        time(&mut now);
        if localtime_r(&now, &mut tm).is_null() {
            return None;
        }
    }
    Some((
        tm.tm_year + 1900,
        (tm.tm_mon + 1).max(1) as u32,
        tm.tm_mday.max(1) as u32,
        tm.tm_hour.max(0) as u32,
        tm.tm_min.max(0) as u32,
        tm.tm_sec.max(0) as u32,
        tm.tm_wday.clamp(0, 6) as u32,
    ))
}

#[cfg(windows)]
fn local_datetime() -> Option<(i32, u32, u32, u32, u32, u32, u32)> {
    #[repr(C)]
    struct SystemTime {
        year: u16,
        month: u16,
        day_of_week: u16,
        day: u16,
        hour: u16,
        minute: u16,
        second: u16,
        milliseconds: u16,
    }
    extern "system" {
        fn GetLocalTime(lp_system_time: *mut SystemTime);
    }
    let mut st = SystemTime {
        year: 0,
        month: 0,
        day_of_week: 0,
        day: 0,
        hour: 0,
        minute: 0,
        second: 0,
        milliseconds: 0,
    };
    unsafe {
        GetLocalTime(&mut st);
    }
    if st.year == 0 {
        return None;
    }
    Some((
        st.year as i32,
        st.month as u32,
        st.day as u32,
        st.hour as u32,
        st.minute as u32,
        st.second as u32,
        st.day_of_week as u32,
    ))
}

#[cfg(not(any(unix, windows)))]
fn local_datetime() -> Option<(i32, u32, u32, u32, u32, u32, u32)> {
    None
}

pub(crate) fn try_map_cn_punctuation(ch: char) -> Option<&'static str> {
    match ch {
        ',' => Some("，"),
        '.' => Some("。"),
        '!' => Some("！"),
        '?' => Some("？"),
        ';' => Some("；"),
        ':' => Some("："),
        '(' => Some("（"),
        ')' => Some("）"),
        '<' => Some("《"),
        '>' => Some("》"),
        '[' => Some("【"),
        ']' => Some("】"),
        '\\' => Some("、"),
        '^' => Some("……"),
        '_' => Some("——"),
        '~' => Some("～"),
        '$' => Some("￥"),
        '`' => Some("·"),
        _ => None,
    }
}

pub(crate) struct VMenuCategory {
    pub(crate) key: &'static str,
    pub(crate) title: &'static str,
    pub(crate) items: &'static [&'static str],
}

pub(crate) const V_MENU_CATEGORIES: &[VMenuCategory] = &[
    VMenuCategory {
        key: "v1",
        title: "标点符号",
        items: &[
            "，", "。", "、", "？", "！", "：", "；", "“", "”", "‘",
            "’", "……", "——", "～", "·", "《", "》", "【", "】", "「",
            "」", "『", "』", "（", "）", "〈", "〉", "〔", "〕", "＠",
            "＃", "＆", "＊", "※", "§", "№", "★", "☆", "●", "○",
            "◎", "◆", "◇", "■", "□", "▲", "△", "▼", "▽", "→",
            "←", "↑", "↓", "↔", "↕", "↗", "↘", "↙", "↖", "•",
            "‧",
        ],
    },
    VMenuCategory {
        key: "v2",
        title: "数字序号",
        items: &[
            "①", "②", "③", "④", "⑤", "⑥", "⑦", "⑧", "⑨", "⑩",
            "⑪", "⑫", "⑬", "⑭", "⑮", "⑯", "⑰", "⑱", "⑲", "⑳",
            "⑴", "⑵", "⑶", "⑷", "⑸", "⑹", "⑺", "⑻", "⑼", "⑽",
            "⒈", "⒉", "⒊", "⒋", "⒌", "⒍", "⒎", "⒏", "⒐", "⒑",
            "Ⅰ", "Ⅱ", "Ⅲ", "Ⅳ", "Ⅴ", "Ⅵ", "Ⅶ", "Ⅷ", "Ⅸ", "Ⅹ",
            "Ⅺ", "Ⅻ", "ⅰ", "ⅱ", "ⅲ", "ⅳ", "ⅴ", "ⅵ", "ⅶ", "ⅷ",
            "ⅸ", "ⅹ", "❶", "❷", "❸", "❹", "❺", "❻", "❼", "❽",
            "❾", "❿", "一", "二", "三", "四", "五", "六", "七", "八",
            "九", "十", "壹", "贰", "叁", "肆", "伍", "陆", "柒", "捌",
            "玖", "拾", "甲", "乙", "丙", "丁", "戊", "己", "庚", "辛",
            "壬", "癸",
        ],
    },
    VMenuCategory {
        key: "v3",
        title: "数学单位",
        items: &[
            "±", "×", "÷", "＝", "≠", "≈", "≡", "＜", "＞", "≤",
            "≥", "∞", "∝", "√", "∛", "∑", "∏", "∫", "∮", "∂",
            "∆", "∇", "∈", "∉", "⊂", "⊃", "⊆", "⊇", "∪", "∩",
            "∅", "∧", "∨", "¬", "⇒", "⇔", "∀", "∃", "∴", "∵",
            "∠", "⊥", "∥", "⌒", "⊙", "°", "′", "″", "℃", "℉",
            "‰", "‱", "％", "㎎", "㎏", "㎜", "㎝", "㎞", "㎡", "㎥",
            "㏄", "㎖", "㎐", "㎑", "㎒", "㎓", "Ω", "μ", "￥", "＄",
            "€", "￡", "￠",
        ],
    },
    VMenuCategory {
        key: "v4",
        title: "日文平假名",
        items: &[
            "あ", "い", "う", "え", "お", "か", "き", "く", "け", "こ",
            "さ", "し", "す", "せ", "そ", "た", "ち", "つ", "て", "と",
            "な", "に", "ぬ", "ね", "の", "は", "ひ", "ふ", "へ", "ほ",
            "ま", "み", "む", "め", "も", "や", "ゆ", "よ", "ら", "り",
            "る", "れ", "ろ", "わ", "を", "ん", "が", "ぎ", "ぐ", "げ",
            "ご", "ざ", "じ", "ず", "ぜ", "ぞ", "だ", "ぢ", "づ", "で",
            "ど", "ば", "び", "ぶ", "べ", "ぼ", "ぱ", "ぴ", "ぷ", "ぺ",
            "ぽ", "ぁ", "ぃ", "ぅ", "ぇ", "ぉ", "っ", "ゃ", "ゅ", "ょ",
        ],
    },
    VMenuCategory {
        key: "v5",
        title: "日文片假名",
        items: &[
            "ア", "イ", "ウ", "エ", "オ", "カ", "キ", "ク", "ケ", "コ",
            "サ", "シ", "ス", "セ", "ソ", "タ", "チ", "ツ", "テ", "ト",
            "ナ", "ニ", "ヌ", "ネ", "ノ", "ハ", "ヒ", "フ", "ヘ", "ホ",
            "マ", "ミ", "ム", "メ", "モ", "ヤ", "ユ", "ヨ", "ラ", "リ",
            "ル", "レ", "ロ", "ワ", "ヲ", "ン", "ガ", "ギ", "グ", "ゲ",
            "ゴ", "ザ", "ジ", "ズ", "ゼ", "ゾ", "ダ", "ヂ", "ヅ", "デ",
            "ド", "バ", "ビ", "ブ", "ベ", "ボ", "パ", "ピ", "プ", "ペ",
            "ポ", "ァ", "ィ", "ゥ", "ェ", "ォ", "ッ", "ャ", "ュ", "ョ",
            "ー",
        ],
    },
    VMenuCategory {
        key: "v6",
        title: "希腊/拉丁",
        items: &[
            "α", "β", "γ", "δ", "ε", "ζ", "η", "θ", "ι", "κ",
            "λ", "μ", "ν", "ξ", "ο", "π", "ρ", "σ", "τ", "υ",
            "φ", "χ", "ψ", "ω", "Α", "Β", "Γ", "Δ", "Ε", "Ζ",
            "Η", "Θ", "Ι", "Κ", "Λ", "Μ", "Ν", "Ξ", "Ο", "Π",
            "Ρ", "Σ", "Τ", "Υ", "Φ", "Χ", "Ψ", "Ω",
        ],
    },
    VMenuCategory {
        key: "v7",
        title: "俄文字母",
        items: &[
            "а", "б", "в", "г", "д", "е", "ё", "ж", "з", "и",
            "й", "к", "л", "м", "н", "о", "п", "р", "с", "т",
            "у", "ф", "х", "ц", "ч", "ш", "щ", "ъ", "ы", "ь",
            "э", "ю", "я", "А", "Б", "В", "Г", "Д", "Е", "Ё",
            "Ж", "З", "И", "Й", "К", "Л", "М", "Н", "О", "П",
            "Р", "С", "Т", "У", "Ф", "Х", "Ц", "Ч", "Ш", "Щ",
            "Ъ", "Ы", "Ь", "Э", "Ю", "Я",
        ],
    },
    VMenuCategory {
        key: "v8",
        title: "拼音/注音",
        items: &[
            "ā", "á", "ǎ", "à", "ō", "ó", "ǒ", "ò", "ē", "é",
            "ě", "è", "ī", "í", "ǐ", "ì", "ū", "ú", "ǔ", "ù",
            "ǖ", "ǘ", "ǚ", "ǜ", "ü", "ê", "ń", "ň", "ǹ", "ㄅ",
            "ㄆ", "ㄇ", "ㄈ", "ㄉ", "ㄊ", "ㄋ", "ㄌ", "ㄍ", "ㄎ", "ㄏ",
            "ㄐ", "ㄑ", "ㄒ", "ㄓ", "ㄔ", "ㄕ", "ㄖ", "ㄗ", "ㄘ", "ㄙ",
            "ㄚ", "ㄛ", "ㄜ", "ㄝ", "ㄞ", "ㄟ", "ㄠ", "ㄡ", "ㄢ", "ㄣ",
            "ㄤ", "ㄥ", "ㄦ", "ㄧ", "ㄨ", "ㄩ",
        ],
    },
    VMenuCategory {
        key: "v9",
        title: "制表符",
        items: &[
            "─", "━", "│", "┃", "┌", "┍", "┎", "┏", "┐", "┑",
            "┒", "┓", "└", "┕", "┖", "┗", "┘", "┙", "┚", "┛",
            "├", "┝", "┞", "┟", "┠", "┡", "┢", "┣", "┤", "┥",
            "┦", "┧", "┨", "┩", "┪", "┫", "┬", "┭", "┮", "┯",
            "┰", "┱", "┲", "┳", "┴", "┵", "┶", "┷", "┸", "┹",
            "┺", "┻", "┼", "┽", "┾", "┿", "╀", "╁", "╂", "╋",
            "═", "║", "╔", "╗", "╚", "╝", "╠", "╣", "╦", "╩",
            "╬",
        ],
    },
];

/// `v` 模式特殊菜单（对标搜狗 v1 标点符号 / v2 数字序号 / v3 数学单位 / v4 日文平假名 等）
pub(crate) fn compose_v_mode(raw: &str) -> Option<(String, Vec<Candidate>, Vec<usize>)> {
    if raw == "v" {
        let mut results: Vec<Candidate> = V_MENU_CATEGORIES
            .iter()
            .map(|cat| Candidate {
                text: cat.title.to_string(),
                pinyin: String::new(),
                annotation: cat.key.to_string(),
            })
            .collect();
        results.push(Candidate {
            text: "v".to_string(),
            pinyin: String::new(),
            annotation: "英文".to_string(),
        });
        let spans = vec![1; results.len()];
        return Some(("v".to_string(), results, spans));
    }

    let cat = V_MENU_CATEGORIES.iter().find(|c| c.key == raw)?;
    let results: Vec<Candidate> = cat
        .items
        .iter()
        .map(|&sym| Candidate {
            text: sym.to_string(),
            pinyin: String::new(),
            annotation: String::new(),
        })
        .collect();
    let spans = vec![raw.len(); results.len()];
    Some((raw.to_string(), results, spans))
}

pub(crate) fn is_v_expr_input(raw: &str) -> bool {
    if raw.len() < 2 || !raw.starts_with('v') {
        return false;
    }
    if V_MENU_CATEGORIES.iter().any(|c| c.key == raw) {
        return false;
    }
    !raw[1..].starts_with(|c: char| c.is_ascii_alphabetic())
}

pub(crate) fn is_v_expr_char(ch: char) -> bool {
    ch.is_ascii_digit() || matches!(ch, '+' | '-' | '*' | '/' | '(' | ')' | '.' | '^' | '%')
}

pub(crate) fn is_url_or_email_input(raw: &str) -> bool {
    let lower = raw.to_ascii_lowercase();
    raw.contains('@')
        || lower.contains("://")
        || lower.starts_with("www.")
        || lower.starts_with("http:")
        || lower.starts_with("https:")
        || lower.starts_with("ftp:")
        || lower.starts_with("localhost:")
}

pub(crate) fn should_enter_url_or_email(raw: &str, ch: char) -> bool {
    if ch == '@' {
        return true;
    }
    let lower = raw.to_ascii_lowercase();
    if ch == '.' && matches!(lower.as_str(), "www" | "http" | "https" | "ftp") {
        return true;
    }
    if ch == ':' && matches!(lower.as_str(), "http" | "https" | "ftp" | "localhost") {
        return true;
    }
    false
}

pub(crate) fn is_url_or_email_body_char(ch: char) -> bool {
    ch.is_ascii_alphanumeric()
        || matches!(
            ch,
            '.' | ':' | '/' | '@' | '-' | '_' | '?' | '=' | '&' | '#' | '%' | '~' | '+'
        )
}

pub(crate) fn compose_url_or_email(raw: &str) -> (String, Vec<Candidate>, Vec<usize>) {
    let cands = vec![Candidate {
        text: raw.to_string(),
        pinyin: String::new(),
        annotation: "网址/邮箱".to_string(),
    }];
    let spans = vec![raw.chars().count()];
    (raw.to_string(), cands, spans)
}

/// `v` 数字大写、金额大写、日期转换与实时算式计算器
pub(crate) fn compose_v_expr(raw: &str) -> (String, Vec<Candidate>, Vec<usize>) {
    let expr = raw.strip_prefix("v'").or_else(|| raw.strip_prefix('v')).unwrap_or(raw);
    let mut results: Vec<Candidate> = Vec::new();
    let mut seen: HashSet<String> = HashSet::new();

    if expr.is_empty() {
        results.push(Candidate {
            text: raw.to_string(),
            pinyin: String::new(),
            annotation: "输入数字/算式".to_string(),
        });
        return (raw.to_string(), results, vec![raw.chars().count()]);
    }

    // 1. 日期格式转换（如 v2026.12.12 / v2026-12-12 / v2026/12/12）
    for cand in format_v_date(expr) {
        if seen.insert(cand.text.clone()) {
            results.push(cand);
        }
    }

    // 2. 纯数字 / 小数：中文小写、中文大写与人民币大写金额
    if is_plain_decimal(expr) {
        for cand in format_v_number(expr) {
            if seen.insert(cand.text.clone()) {
                results.push(cand);
            }
        }
    } else if has_math_operator(expr) {
        // 3. 实时算式计算器（如 v1+2*3、v(50+30)/4、v2^10）
        if let Some(val) = eval_math_expr(expr) {
            if let Some(res_str) = format_calc_number(val) {
                if seen.insert(res_str.clone()) {
                    results.push(Candidate {
                        text: res_str.clone(),
                        pinyin: String::new(),
                        annotation: "计算结果".to_string(),
                    });
                }
                let eq = format!("{expr}={res_str}");
                if seen.insert(eq.clone()) {
                    results.push(Candidate {
                        text: eq,
                        pinyin: String::new(),
                        annotation: "算式".to_string(),
                    });
                }
                if is_plain_decimal(&res_str) && !res_str.starts_with('-') {
                    for cand in format_v_number(&res_str) {
                        if seen.insert(cand.text.clone()) {
                            results.push(cand);
                        }
                    }
                }
            }
        }
    }

    // 4. 兜底输出原始表达式本身
    if seen.insert(expr.to_string()) {
        results.push(Candidate {
            text: expr.to_string(),
            pinyin: String::new(),
            annotation: "原文".to_string(),
        });
    }

    let spans = vec![raw.chars().count(); results.len()];
    (raw.to_string(), results, spans)
}

fn is_plain_decimal(s: &str) -> bool {
    if s.is_empty() {
        return false;
    }
    let mut dots = 0usize;
    let mut digits_before = 0usize;
    let mut digits_after = 0usize;
    for ch in s.chars() {
        if ch == '.' {
            dots += 1;
            if dots > 1 {
                return false;
            }
        } else if ch.is_ascii_digit() {
            if dots == 0 {
                digits_before += 1;
            } else {
                digits_after += 1;
            }
        } else {
            return false;
        }
    }
    digits_before > 0 && (dots == 0 || digits_after > 0)
}

fn has_math_operator(s: &str) -> bool {
    s.chars()
        .any(|c| matches!(c, '+' | '-' | '*' | '/' | '^' | '%' | '(' | ')'))
}

fn format_v_date(expr: &str) -> Vec<Candidate> {
    let sep = if expr.matches('.').count() == 2 && !expr.contains(['-', '/']) {
        '.'
    } else if expr.matches('-').count() == 2 && !expr.contains(['.', '/']) {
        '-'
    } else if expr.matches('/').count() == 2 && !expr.contains(['.', '-']) {
        '/'
    } else {
        return Vec::new();
    };
    let parts: Vec<&str> = expr.split(sep).collect();
    if parts.len() != 3 || parts[0].len() != 4 {
        return Vec::new();
    }
    let (Ok(year), Ok(month), Ok(day)) = (
        parts[0].parse::<u32>(),
        parts[1].parse::<u32>(),
        parts[2].parse::<u32>(),
    ) else {
        return Vec::new();
    };
    if !(1000..=9999).contains(&year) || !(1..=12).contains(&month) || !(1..=31).contains(&day) {
        return Vec::new();
    }

    const CN_DIGITS: [char; 10] = ['〇', '一', '二', '三', '四', '五', '六', '七', '八', '九'];
    let cn_year: String = parts[0]
        .bytes()
        .map(|b| CN_DIGITS[(b - b'0') as usize])
        .collect();
    let cn_month = int_to_cn(&month.to_string(), false);
    let cn_day = int_to_cn(&day.to_string(), false);

    vec![
        Candidate {
            text: format!("{year}年{month}月{day}日"),
            pinyin: String::new(),
            annotation: "日期".to_string(),
        },
        Candidate {
            text: format!("{cn_year}年{cn_month}月{cn_day}日"),
            pinyin: String::new(),
            annotation: "中文日期".to_string(),
        },
        Candidate {
            text: format!("{year:04}-{month:02}-{day:02}"),
            pinyin: String::new(),
            annotation: "标准日期".to_string(),
        },
    ]
}

fn format_v_number(expr: &str) -> Vec<Candidate> {
    let (int_raw, frac_opt) = match expr.split_once('.') {
        Some((i, f)) => (i, Some(f)),
        None => (expr, None),
    };
    let int_trimmed = int_raw.trim_start_matches('0');
    let int_clean = if int_trimmed.is_empty() { "0" } else { int_trimmed };
    if int_clean.len() > 16 {
        return Vec::new();
    }

    const LOWER_DIGITS: [char; 10] = ['零', '一', '二', '三', '四', '五', '六', '七', '八', '九'];
    const UPPER_DIGITS: [char; 10] = ['零', '壹', '贰', '叁', '肆', '伍', '陆', '柒', '捌', '玖'];

    let mut lower = int_to_cn(int_clean, false);
    let mut upper = int_to_cn(int_clean, true);
    if let Some(frac) = frac_opt {
        lower.push('点');
        upper.push('点');
        for b in frac.bytes() {
            let d = (b - b'0') as usize;
            lower.push(LOWER_DIGITS[d]);
            upper.push(UPPER_DIGITS[d]);
        }
    }

    let mut out = vec![
        Candidate {
            text: lower,
            pinyin: String::new(),
            annotation: "小写数字".to_string(),
        },
        Candidate {
            text: upper,
            pinyin: String::new(),
            annotation: "大写数字".to_string(),
        },
    ];

    if let Some(rmb) = format_rmb_uppercase(int_clean, frac_opt) {
        out.push(Candidate {
            text: rmb,
            pinyin: String::new(),
            annotation: "人民币大写".to_string(),
        });
    }
    out
}

fn int_to_cn(digits: &str, upper: bool) -> String {
    if digits == "0" {
        return "零".to_string();
    }
    let chars: &[char; 10] = if upper {
        &['零', '壹', '贰', '叁', '肆', '伍', '陆', '柒', '捌', '玖']
    } else {
        &['零', '一', '二', '三', '四', '五', '六', '七', '八', '九']
    };
    let small_units: &[&str; 4] = if upper {
        &["", "拾", "佰", "仟"]
    } else {
        &["", "十", "百", "千"]
    };
    let big_units: &[&str; 4] = &["", "万", "亿", "兆"];

    let bytes = digits.as_bytes();
    let len = bytes.len();
    let sections = (len + 3) / 4;
    let mut out = String::new();
    let mut need_zero = false;

    for sec_idx in (0..sections).rev() {
        let end = len - sec_idx * 4;
        let start = end.saturating_sub(4);
        let sec = &bytes[start..end];
        let sec_val_nonzero = sec.iter().any(|&b| b != b'0');

        if !sec_val_nonzero {
            if !out.is_empty() {
                need_zero = true;
            }
            continue;
        }

        let mut sec_str = String::new();
        let mut sec_zero = false;
        for (i, &b) in sec.iter().enumerate() {
            let d = (b - b'0') as usize;
            let unit_pos = sec.len() - 1 - i;
            if d == 0 {
                if !sec_str.is_empty() {
                    sec_zero = true;
                } else {
                    need_zero = true;
                }
            } else {
                if need_zero || sec_zero {
                    if !out.is_empty() || !sec_str.is_empty() {
                        sec_str.push('零');
                    }
                    need_zero = false;
                    sec_zero = false;
                }
                // 小写数字在首位为 "一十..." 且小于二十时简化为 "十..."
                if !upper && out.is_empty() && sec_str.is_empty() && d == 1 && unit_pos == 1 {
                    sec_str.push_str(small_units[unit_pos]);
                } else {
                    sec_str.push(chars[d]);
                    sec_str.push_str(small_units[unit_pos]);
                }
            }
        }
        out.push_str(&sec_str);
        out.push_str(big_units[sec_idx]);
        need_zero = sec.last() == Some(&b'0');
    }

    if out.is_empty() {
        "零".to_string()
    } else {
        out
    }
}

fn format_rmb_uppercase(int_clean: &str, frac_opt: Option<&str>) -> Option<String> {
    const UPPER_DIGITS: [char; 10] = ['零', '壹', '贰', '叁', '肆', '伍', '陆', '柒', '捌', '玖'];
    let jiao = frac_opt
        .and_then(|f| f.as_bytes().first().copied())
        .map(|b| (b - b'0') as usize)
        .unwrap_or(0);
    let fen = frac_opt
        .and_then(|f| f.as_bytes().get(1).copied())
        .map(|b| (b - b'0') as usize)
        .unwrap_or(0);

    let mut out = String::new();
    if int_clean != "0" || (jiao == 0 && fen == 0) {
        out.push_str(&int_to_cn(int_clean, true));
        out.push('元');
    }

    if jiao == 0 && fen == 0 {
        out.push('整');
        return Some(out);
    }

    if jiao > 0 {
        out.push(UPPER_DIGITS[jiao]);
        out.push('角');
    } else if int_clean != "0" {
        out.push('零');
    }
    if fen > 0 {
        out.push(UPPER_DIGITS[fen]);
        out.push('分');
    }
    Some(out)
}

fn eval_math_expr(expr: &str) -> Option<f64> {
    struct ExprParser<'a> {
        bytes: &'a [u8],
        pos: usize,
    }

    impl<'a> ExprParser<'a> {
        fn peek(&self) -> Option<u8> {
            self.bytes.get(self.pos).copied()
        }

        fn parse_expr(&mut self) -> Option<f64> {
            let mut left = self.parse_term()?;
            while let Some(op @ (b'+' | b'-')) = self.peek() {
                self.pos += 1;
                let right = self.parse_term()?;
                left = if op == b'+' { left + right } else { left - right };
            }
            Some(left)
        }

        fn parse_term(&mut self) -> Option<f64> {
            let mut left = self.parse_power()?;
            while let Some(op @ (b'*' | b'/' | b'%')) = self.peek() {
                self.pos += 1;
                let right = self.parse_power()?;
                left = match op {
                    b'*' => left * right,
                    b'/' => {
                        if right == 0.0 {
                            return None;
                        }
                        left / right
                    }
                    b'%' => {
                        if right == 0.0 {
                            return None;
                        }
                        left % right
                    }
                    _ => unreachable!(),
                };
            }
            Some(left)
        }

        fn parse_power(&mut self) -> Option<f64> {
            let base = self.parse_unary()?;
            if self.peek() == Some(b'^') {
                self.pos += 1;
                let exp = self.parse_power()?;
                Some(base.powf(exp))
            } else {
                Some(base)
            }
        }

        fn parse_unary(&mut self) -> Option<f64> {
            match self.peek() {
                Some(b'+') => {
                    self.pos += 1;
                    self.parse_unary()
                }
                Some(b'-') => {
                    self.pos += 1;
                    Some(-self.parse_unary()?)
                }
                _ => self.parse_primary(),
            }
        }

        fn parse_primary(&mut self) -> Option<f64> {
            if self.peek() == Some(b'(') {
                self.pos += 1;
                let val = self.parse_expr()?;
                if self.peek() != Some(b')') {
                    return None;
                }
                self.pos += 1;
                return Some(val);
            }
            let start = self.pos;
            let mut saw_digit = false;
            let mut saw_dot = false;
            while let Some(b) = self.peek() {
                if b.is_ascii_digit() {
                    saw_digit = true;
                    self.pos += 1;
                } else if b == b'.' && !saw_dot {
                    saw_dot = true;
                    self.pos += 1;
                } else {
                    break;
                }
            }
            if !saw_digit {
                return None;
            }
            std::str::from_utf8(&self.bytes[start..self.pos])
                .ok()?
                .parse::<f64>()
                .ok()
        }
    }

    let mut parser = ExprParser {
        bytes: expr.as_bytes(),
        pos: 0,
    };
    let val = parser.parse_expr()?;
    if parser.pos != parser.bytes.len() || !val.is_finite() {
        return None;
    }
    Some(val)
}

fn format_calc_number(val: f64) -> Option<String> {
    if !val.is_finite() {
        return None;
    }
    if (val - val.round()).abs() < 1e-9 && val.abs() < 1e15 {
        let rounded = val.round() as i64;
        return Some(if rounded == 0 {
            "0".to_string()
        } else {
            rounded.to_string()
        });
    }
    let formatted = format!("{val:.10}");
    let trimmed = formatted.trim_end_matches('0').trim_end_matches('.');
    Some(if trimmed == "-0" {
        "0".to_string()
    } else {
        trimmed.to_string()
    })
}

pub(crate) fn detect_default_user_dict_path() -> Option<PathBuf> {
    if cfg!(test) {
        return None;
    }
    if std::path::Path::new("dicts").is_dir() {
        return Some(PathBuf::from("dicts/user_dict.tsv"));
    }
    if std::path::Path::new("core/dicts").is_dir() {
        return Some(PathBuf::from("core/dicts/user_dict.tsv"));
    }
    std::env::var_os("HOME").map(|home| PathBuf::from(home).join(".xiaoxiong/user_dict.tsv"))
}
