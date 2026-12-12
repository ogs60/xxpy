//! 拼音音节表与输入串切分图（DAG）构建

/// 双拼方案配置
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ShuangpinScheme {
    /// 全拼（默认）
    #[default]
    Full = 0,
    /// 小鹤双拼
    Xiaohe = 1,
    /// 自然码双拼
    Ziranma = 2,
    /// 微软双拼
    Microsoft = 3,
    /// 搜狗双拼
    Sogou = 4,
}

impl ShuangpinScheme {
    pub fn from_u32(v: u32) -> Self {
        match v {
            1 => Self::Xiaohe,
            2 => Self::Ziranma,
            3 => Self::Microsoft,
            4 => Self::Sogou,
            _ => Self::Full,
        }
    }

    pub fn to_u32(self) -> u32 {
        self as u32
    }

    pub fn uses_semicolon(self) -> bool {
        matches!(self, Self::Microsoft | Self::Sogou)
    }

    pub fn display_name(self) -> &'static str {
        match self {
            Self::Full => "全拼",
            Self::Xiaohe => "小鹤双拼",
            Self::Ziranma => "自然码双拼",
            Self::Microsoft => "微软双拼",
            Self::Sogou => "搜狗双拼",
        }
    }
}

/// 音节片段匹配类型
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SegmentKind {
    /// 完整合法拼音音节（如 "xiao", "xian", "zh" 不属于完整音节）
    Exact,
    /// 末尾未输入完成的音节前缀（如输入 "pin y" 中的 "y"，或 "zh"）
    Prefix,
    /// 声母简拼（如 "z" -> zhong/zai/...，"zh" -> zhong/zhe/...）
    Initial,
    /// 常见拼写手误/变体纠错（如相邻字母敲反 "zhogn"->"zhong"、"xioa"->"xiao"，或 jv->ju）
    Typo,
}

/// 切分图中的一条音节边（对应原始 chunk 内的字节区间）
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SyllableEdge<'a> {
    pub start: usize,
    pub end: usize,
    /// 原始输入切片
    pub text: &'a str,
    /// 归一化/纠错后的目标音节文本（Exact/Prefix/Initial 时等于 text，Typo 时为目标音节）
    pub resolved: &'a str,
    pub kind: SegmentKind,
}

/// 模糊音配置（支持位掩码控制）
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct FuzzyConfig {
    pub zh_z: bool,
    pub ch_c: bool,
    pub sh_s: bool,
    pub an_ang: bool,
    pub en_eng: bool,
    pub in_ing: bool,
    pub ian_iang: bool,
    pub uan_uang: bool,
    pub n_l: bool,
    pub f_h: bool,
    pub r_l: bool,
}

impl Default for FuzzyConfig {
    fn default() -> Self {
        Self {
            zh_z: true,
            ch_c: true,
            sh_s: true,
            an_ang: true,
            en_eng: true,
            in_ing: true,
            ian_iang: true,
            uan_uang: true,
            n_l: false,
            f_h: false,
            r_l: false,
        }
    }
}

impl FuzzyConfig {
    pub const FLAG_ZH_Z: u32 = 1 << 0;
    pub const FLAG_CH_C: u32 = 1 << 1;
    pub const FLAG_SH_S: u32 = 1 << 2;
    pub const FLAG_AN_ANG: u32 = 1 << 3;
    pub const FLAG_EN_ENG: u32 = 1 << 4;
    pub const FLAG_IN_ING: u32 = 1 << 5;
    pub const FLAG_IAN_IANG: u32 = 1 << 6;
    pub const FLAG_UAN_UANG: u32 = 1 << 7;
    pub const FLAG_N_L: u32 = 1 << 8;
    pub const FLAG_F_H: u32 = 1 << 9;
    pub const FLAG_R_L: u32 = 1 << 10;

    pub fn from_flags(flags: u32) -> Self {
        Self {
            zh_z: flags & Self::FLAG_ZH_Z != 0,
            ch_c: flags & Self::FLAG_CH_C != 0,
            sh_s: flags & Self::FLAG_SH_S != 0,
            an_ang: flags & Self::FLAG_AN_ANG != 0,
            en_eng: flags & Self::FLAG_EN_ENG != 0,
            in_ing: flags & Self::FLAG_IN_ING != 0,
            ian_iang: flags & Self::FLAG_IAN_IANG != 0,
            uan_uang: flags & Self::FLAG_UAN_UANG != 0,
            n_l: flags & Self::FLAG_N_L != 0,
            f_h: flags & Self::FLAG_F_H != 0,
            r_l: flags & Self::FLAG_R_L != 0,
        }
    }

    pub fn to_flags(self) -> u32 {
        let mut f = 0u32;
        if self.zh_z { f |= Self::FLAG_ZH_Z; }
        if self.ch_c { f |= Self::FLAG_CH_C; }
        if self.sh_s { f |= Self::FLAG_SH_S; }
        if self.an_ang { f |= Self::FLAG_AN_ANG; }
        if self.en_eng { f |= Self::FLAG_EN_ENG; }
        if self.in_ing { f |= Self::FLAG_IN_ING; }
        if self.ian_iang { f |= Self::FLAG_IAN_IANG; }
        if self.uan_uang { f |= Self::FLAG_UAN_UANG; }
        if self.n_l { f |= Self::FLAG_N_L; }
        if self.f_h { f |= Self::FLAG_F_H; }
        if self.r_l { f |= Self::FLAG_R_L; }
        f
    }
}

/// 标准普通话合法无调全拼单音节集合（含常用复韵母及 er/o/a/e 等零声母音节）
const VALID_SYLLABLES: &[&str] = &[
    "a", "ai", "an", "ang", "ao",
    "ba", "bai", "ban", "bang", "bao", "bei", "ben", "beng", "bi", "bian", "biao", "bie", "bin", "bing", "bo", "bu",
    "ca", "cai", "can", "cang", "cao", "ce", "cen", "ceng", "cha", "chai", "chan", "chang", "chao", "che", "chen", "cheng", "chi", "chong", "chou", "chu", "chua", "chuai", "chuan", "chuang", "chui", "chun", "chuo", "ci", "cong", "cou", "cu", "cuan", "cui", "cun", "cuo",
    "da", "dai", "dan", "dang", "dao", "de", "dei", "den", "deng", "di", "dia", "dian", "diao", "die", "ding", "diu", "dong", "dou", "du", "duan", "dui", "dun", "duo",
    "e", "ei", "en", "eng", "er",
    "fa", "fan", "fang", "fei", "fen", "feng", "fiao", "fo", "fou", "fu",
    "ga", "gai", "gan", "gang", "gao", "ge", "gei", "gen", "geng", "gong", "gou", "gu", "gua", "guai", "guan", "guang", "gui", "gun", "guo",
    "ha", "hai", "han", "hang", "hao", "he", "hei", "hen", "heng", "hong", "hou", "hu", "hua", "huai", "huan", "huang", "hui", "hun", "huo",
    "ji", "jia", "jian", "jiang", "jiao", "jie", "jin", "jing", "jiong", "jiu", "ju", "juan", "jue", "jun",
    "ka", "kai", "kan", "kang", "kao", "ke", "kei", "ken", "keng", "kong", "kou", "ku", "kua", "kuai", "kuan", "kuang", "kui", "kun", "kuo",
    "la", "lai", "lan", "lang", "lao", "le", "lei", "leng", "li", "lia", "lian", "liang", "liao", "lie", "lin", "ling", "liu", "lo", "long", "lou", "lu", "luan", "lue", "lun", "luo", "lv", "lve",
    "ma", "mai", "man", "mang", "mao", "me", "mei", "men", "meng", "mi", "mian", "miao", "mie", "min", "ming", "miu", "mo", "mou", "mu",
    "na", "nai", "nan", "nang", "nao", "ne", "nei", "nen", "neng", "ni", "nian", "niang", "niao", "nie", "nin", "ning", "niu", "nong", "nou", "nu", "nuan", "nue", "nun", "nuo", "nv", "nve",
    "o", "ou",
    "pa", "pai", "pan", "pang", "pao", "pei", "pen", "peng", "pi", "pian", "piao", "pie", "pin", "ping", "po", "pou", "pu",
    "qi", "qia", "qian", "qiang", "qiao", "qie", "qin", "qing", "qiong", "qiu", "qu", "quan", "que", "qun",
    "ran", "rang", "rao", "re", "ren", "reng", "ri", "rong", "rou", "ru", "rua", "ruan", "rui", "run", "ruo",
    "sa", "sai", "san", "sang", "sao", "se", "sen", "seng", "sha", "shai", "shan", "shang", "shao", "she", "shei", "shen", "sheng", "shi", "shou", "shu", "shua", "shuai", "shuan", "shuang", "shui", "shun", "shuo", "si", "song", "sou", "su", "suan", "sui", "sun", "suo",
    "ta", "tai", "tan", "tang", "tao", "te", "tei", "teng", "ti", "tian", "tiao", "tie", "ting", "tong", "tou", "tu", "tuan", "tui", "tun", "tuo",
    "wa", "wai", "wan", "wang", "wei", "wen", "weng", "wo", "wu",
    "xi", "xia", "xian", "xiang", "xiao", "xie", "xin", "xing", "xiong", "xiu", "xu", "xuan", "xue", "xun",
    "ya", "yan", "yang", "yao", "ye", "yi", "yin", "ying", "yo", "yong", "you", "yu", "yuan", "yue", "yun",
    "za", "zai", "zan", "zang", "zao", "ze", "zei", "zen", "zeng", "zha", "zhai", "zhan", "zhang", "zhao", "zhe", "zhei", "zhen", "zheng", "zhi", "zhong", "zhou", "zhu", "zhua", "zhuai", "zhuan", "zhuang", "zhui", "zhun", "zhuo", "zi", "zong", "zou", "zu", "zuan", "zui", "zun", "zuo",
];

/// 判断字符串是否为合法完整全拼单音节
pub fn is_valid_syllable(s: &str) -> bool {
    VALID_SYLLABLES.binary_search(&s).is_ok()
}

/// 若为合法全拼单音节，返回静态生命周期切片引用
pub fn find_valid_syllable(s: &str) -> Option<&'static str> {
    VALID_SYLLABLES.binary_search(&s).ok().map(|idx| VALID_SYLLABLES[idx])
}

/// 常见 v/u 习惯别名（j/q/x/y 后输入 v 代替 u）
pub fn resolve_alias_syllable(s: &str) -> Option<&'static str> {
    match s {
        "jv" => Some("ju"),
        "jve" => Some("jue"),
        "jvan" => Some("juan"),
        "jvn" => Some("jun"),
        "qv" => Some("qu"),
        "qve" => Some("que"),
        "qvan" => Some("quan"),
        "qvn" => Some("qun"),
        "xv" => Some("xu"),
        "xve" => Some("xue"),
        "xvan" => Some("xuan"),
        "xvn" => Some("xun"),
        "yv" => Some("yu"),
        "yve" => Some("yue"),
        "yvan" => Some("yuan"),
        "yvn" => Some("yun"),
        _ => None,
    }
}

/// 将输入拼写中的 `nue`/`lue`（及 `ü` 变体）归一化为词库统一键 `nve`/`lve`/`nv`/`lv`
pub fn canonicalize_syllable(syl: &str) -> &str {
    match syl {
        "nue" | "nüe" => "nve",
        "lue" | "lüe" => "lve",
        "nü" => "nv",
        "lü" => "lv",
        _ => resolve_alias_syllable(syl).unwrap_or(syl),
    }
}

/// 返回单音节的模糊音等价候选列表（不含自身，已验证为合法音节）
pub fn fuzzy_syllable_variants(syl: &str, cfg: &FuzzyConfig) -> Vec<&'static str> {
    let mut initial_forms: [&str; 2] = [syl, ""];
    let mut init_count = 1usize;

    // 声母模糊替换（生成替换声母后的临时字符串需要堆分配，先用栈上拼装或小 String）
    let mut swapped_init: Option<String> = None;
    if cfg.zh_z && syl.starts_with("zh") {
        swapped_init = Some(format!("z{}", &syl[2..]));
    } else if cfg.zh_z && syl.starts_with('z') && !syl.starts_with("zh") {
        swapped_init = Some(format!("zh{}", &syl[1..]));
    } else if cfg.ch_c && syl.starts_with("ch") {
        swapped_init = Some(format!("c{}", &syl[2..]));
    } else if cfg.ch_c && syl.starts_with('c') && !syl.starts_with("ch") {
        swapped_init = Some(format!("ch{}", &syl[1..]));
    } else if cfg.sh_s && syl.starts_with("sh") {
        swapped_init = Some(format!("s{}", &syl[2..]));
    } else if cfg.sh_s && syl.starts_with('s') && !syl.starts_with("sh") {
        swapped_init = Some(format!("sh{}", &syl[1..]));
    } else if cfg.n_l && syl.starts_with('n') {
        swapped_init = Some(format!("l{}", &syl[1..]));
    } else if cfg.n_l && syl.starts_with('l') {
        swapped_init = Some(format!("n{}", &syl[1..]));
    } else if cfg.f_h && syl.starts_with('f') {
        swapped_init = Some(format!("h{}", &syl[1..]));
    } else if cfg.f_h && syl.starts_with('h') {
        swapped_init = Some(format!("f{}", &syl[1..]));
    } else if cfg.r_l && syl.starts_with('r') {
        swapped_init = Some(format!("l{}", &syl[1..]));
    } else if cfg.r_l && syl.starts_with('l') {
        swapped_init = Some(format!("r{}", &syl[1..]));
    }

    if let Some(ref s) = swapped_init {
        initial_forms[1] = s.as_str();
        init_count = 2;
    }

    let mut out: Vec<&'static str> = Vec::with_capacity(4);
    let mut push_valid = |cand: &str| {
        if cand != syl {
            if let Some(valid) = find_valid_syllable(cand) {
                if !out.contains(&valid) {
                    out.push(valid);
                }
            }
        }
    };

    for base in &initial_forms[..init_count] {
        push_valid(base);
        if cfg.ian_iang && base.ends_with("iang") {
            push_valid(&format!("{}ian", &base[..base.len() - 4]));
        } else if cfg.ian_iang && base.ends_with("ian") {
            push_valid(&format!("{}iang", &base[..base.len() - 3]));
        } else if cfg.uan_uang && base.ends_with("uang") {
            push_valid(&format!("{}uan", &base[..base.len() - 4]));
        } else if cfg.uan_uang && base.ends_with("uan") {
            push_valid(&format!("{}uang", &base[..base.len() - 3]));
        } else if cfg.an_ang && base.ends_with("ang") && !base.ends_with("iang") && !base.ends_with("uang") {
            push_valid(&format!("{}an", &base[..base.len() - 3]));
        } else if cfg.an_ang && base.ends_with("an") && !base.ends_with("ian") && !base.ends_with("uan") {
            push_valid(&format!("{}ang", &base[..base.len() - 2]));
        } else if cfg.en_eng && base.ends_with("eng") {
            push_valid(&format!("{}en", &base[..base.len() - 3]));
        } else if cfg.en_eng && base.ends_with("en") {
            push_valid(&format!("{}eng", &base[..base.len() - 2]));
        } else if cfg.in_ing && base.ends_with("ing") {
            push_valid(&format!("{}in", &base[..base.len() - 3]));
        } else if cfg.in_ing && base.ends_with("in") {
            push_valid(&format!("{}ing", &base[..base.len() - 2]));
        }
    }

    out
}

/// 识别相邻字母敲反的单音节手误（如 "zhogn"->"zhong", "xioa"->"xiao", "mne"->"men", "tina"->"tian"）
pub fn find_typo_syllables(slice: &str) -> Vec<&'static str> {
    let len = slice.len();
    if !(3..=6).contains(&len) || !slice.is_ascii() || is_valid_syllable(slice) {
        return Vec::new();
    }
    let bytes = slice.as_bytes();
    let mut out = Vec::new();
    let mut buf = [0u8; 6];
    for i in 0..(len - 1) {
        if bytes[i] == bytes[i + 1] {
            continue;
        }
        buf[..len].copy_from_slice(bytes);
        buf.swap(i, i + 1);
        if let Ok(swapped) = std::str::from_utf8(&buf[..len]) {
            if let Some(valid) = find_valid_syllable(swapped) {
                if !out.contains(&valid) {
                    out.push(valid);
                }
            }
        }
    }
    out
}

/// 判断字符串是否为某合法音节的真前缀（或本身就是合法音节）
pub fn is_syllable_prefix(s: &str) -> bool {
    if s.is_empty() || s.len() > 6 {
        return false;
    }
    let idx = VALID_SYLLABLES.partition_point(|&syl| syl < s);
    VALID_SYLLABLES
        .get(idx)
        .map_or(false, |syl| syl.starts_with(s))
}

/// 返回所有以给定前缀开头的合法音节（用于末尾未打完音节的候选展开）
pub fn matching_syllables(prefix: &str) -> Vec<&'static str> {
    if prefix.is_empty() {
        return Vec::new();
    }
    let idx = VALID_SYLLABLES.partition_point(|&syl| syl < prefix);
    VALID_SYLLABLES[idx..]
        .iter()
        .take_while(|syl| syl.starts_with(prefix))
        .copied()
        .collect()
}

/// 判断是否是有效声母（包含单字母声母及 zh/ch/sh，以及可做零声母简拼的 a/e/o）
pub fn is_valid_initial(s: &str) -> bool {
    matches!(
        s,
        "b" | "p"
            | "m"
            | "f"
            | "d"
            | "t"
            | "n"
            | "l"
            | "g"
            | "k"
            | "h"
            | "j"
            | "q"
            | "x"
            | "z"
            | "c"
            | "s"
            | "r"
            | "y"
            | "w"
            | "zh"
            | "ch"
            | "sh"
            | "a"
            | "e"
            | "o"
    )
}

/// 返回音节的首声母键（用于简拼索引，如 "zhong" -> "z", "xiao" -> "x"）
pub fn syllable_initial_char(syllable: &str) -> Option<char> {
    syllable.chars().next()
}

/// 为完整拼音字母串（已剥离 `'`，并通过 `forced_boundaries` 标记不可跨越的分词点）构建音节 DAG。
/// `forced_boundaries[k] == true` 表示字母下标 `k` 之前存在用户手动输入的 `'`，任何单音节边不得跨越 `k`。
pub fn build_dag_with_boundaries<'a>(
    letters: &'a str,
    forced_boundaries: &[bool],
    allow_tail_prefix: bool,
) -> Vec<Vec<SyllableEdge<'a>>> {
    let n = letters.len();
    let mut adj = vec![Vec::new(); n];
    if n == 0 || !letters.is_ascii() {
        return adj;
    }

    for start in 0..n {
        let max_len = (n - start).min(6);
        for len in (1..=max_len).rev() {
            let end = start + len;
            // 若 [start+1 .. end] 内部包含强制分词边界，则该单音节边不可跨越
            if (start + 1..end).any(|idx| forced_boundaries.get(idx).copied().unwrap_or(false)) {
                continue;
            }
            let slice = &letters[start..end];

            let mut emitted_prefix = false;
            if let Some(valid) = find_valid_syllable(slice) {
                adj[start].push(SyllableEdge {
                    start,
                    end,
                    text: slice,
                    resolved: valid,
                    kind: SegmentKind::Exact,
                });
            } else if let Some(alias) = resolve_alias_syllable(slice) {
                adj[start].push(SyllableEdge {
                    start,
                    end,
                    text: slice,
                    resolved: alias,
                    kind: SegmentKind::Exact,
                });
            } else if allow_tail_prefix && end == n && is_syllable_prefix(slice) {
                emitted_prefix = true;
                adj[start].push(SyllableEdge {
                    start,
                    end,
                    text: slice,
                    resolved: slice,
                    kind: SegmentKind::Prefix,
                });
            }

            // 声母简拼边（支持 zg / xxpy / nh / xiaoxpy 等简拼与混拼；若末尾已发 Prefix 则不重复发相同 Initial）
            if !emitted_prefix && len <= 2 && is_valid_initial(slice) && !is_valid_syllable(slice) {
                adj[start].push(SyllableEdge {
                    start,
                    end,
                    text: slice,
                    resolved: slice,
                    kind: SegmentKind::Initial,
                });
            }

            // 相邻字母敲反纠错（不覆盖合法音节与光标末尾未打完的音节前缀）
            if len >= 3
                && !is_valid_syllable(slice)
                && resolve_alias_syllable(slice).is_none()
                && !(allow_tail_prefix && end == n && is_syllable_prefix(slice))
            {
                for target in find_typo_syllables(slice) {
                    adj[start].push(SyllableEdge {
                        start,
                        end,
                        text: slice,
                        resolved: target,
                        kind: SegmentKind::Typo,
                    });
                }
            }
        }
    }

    adj
}

/// 为单个连续拼音块（不含分词符 `'`）构建音节有向无环图。
pub fn build_chunk_dag<'a>(chunk: &'a str, is_final_chunk: bool) -> Vec<Vec<SyllableEdge<'a>>> {
    let boundaries = vec![false; chunk.len()];
    build_dag_with_boundaries(chunk, &boundaries, is_final_chunk)
}

/// 根据双拼方案将首字母键展开为可能的声母
pub fn shuangpin_initials_for_key(scheme: ShuangpinScheme, key: char) -> &'static [&'static str] {
    if scheme == ShuangpinScheme::Full {
        return &[];
    }
    match key {
        'v' => &["zh"],
        'i' => &["ch"],
        'u' => &["sh"],
        'b' => &["b"],
        'p' => &["p"],
        'm' => &["m"],
        'f' => &["f"],
        'd' => &["d"],
        't' => &["t"],
        'n' => &["n"],
        'l' => &["l"],
        'g' => &["g"],
        'k' => &["k"],
        'h' => &["h"],
        'j' => &["j"],
        'q' => &["q"],
        'x' => &["x"],
        'r' => &["r"],
        'z' => &["z"],
        'c' => &["c"],
        's' => &["s"],
        'y' => &["y"],
        'w' => &["w"],
        'a' => &["a"],
        'e' => &["e"],
        'o' => &["o"],
        _ => &[],
    }
}

fn shuangpin_finals_for_key(scheme: ShuangpinScheme, key: char) -> &'static [&'static str] {
    match scheme {
        ShuangpinScheme::Full => &[],
        ShuangpinScheme::Xiaohe => match key {
            'a' => &["a"],
            'o' => &["o", "uo"],
            'e' => &["e"],
            'i' => &["i"],
            'u' => &["u"],
            'v' => &["v", "ui"],
            'q' => &["iu"],
            'w' => &["ei"],
            'r' => &["uan"],
            't' => &["ue", "ve"],
            'y' => &["un"],
            'p' => &["ie"],
            's' => &["ong", "iong"],
            'd' => &["ai"],
            'f' => &["en"],
            'g' => &["eng"],
            'h' => &["ang"],
            'j' => &["an"],
            'k' => &["ing", "uai"],
            'l' => &["iang", "uang"],
            'z' => &["ou"],
            'x' => &["ia", "ua"],
            'c' => &["ao"],
            'b' => &["in"],
            'n' => &["iao"],
            'm' => &["ian"],
            _ => &[],
        },
        ShuangpinScheme::Ziranma => match key {
            'a' => &["a"],
            'o' => &["o", "uo"],
            'e' => &["e"],
            'i' => &["i"],
            'u' => &["u"],
            'v' => &["ui", "v"],
            'q' => &["iu"],
            'w' => &["ia", "ua"],
            'r' => &["uan", "er"],
            't' => &["ue", "ve"],
            'y' => &["uai", "ing"],
            'p' => &["un"],
            's' => &["ong", "iong"],
            'd' => &["iang", "uang"],
            'f' => &["en"],
            'g' => &["eng"],
            'h' => &["ang"],
            'j' => &["an"],
            'k' => &["ao"],
            'l' => &["ai"],
            'z' => &["ei"],
            'x' => &["ie"],
            'c' => &["iao"],
            'b' => &["ou"],
            'n' => &["in"],
            'm' => &["ian"],
            _ => &[],
        },
        ShuangpinScheme::Microsoft => match key {
            'a' => &["a"],
            'o' => &["o", "uo"],
            'e' => &["e"],
            'i' => &["i"],
            'u' => &["u"],
            'v' => &["ui", "ve"],
            'q' => &["iu"],
            'w' => &["ia", "ua"],
            'r' => &["uan", "er"],
            't' => &["ue"],
            'y' => &["uai", "v"],
            'p' => &["un"],
            's' => &["ong", "iong"],
            'd' => &["iang", "uang"],
            'f' => &["en"],
            'g' => &["eng"],
            'h' => &["ang"],
            'j' => &["an"],
            'k' => &["ao"],
            'l' => &["ai"],
            'z' => &["ei"],
            'x' => &["ie"],
            'c' => &["iao"],
            'b' => &["ou"],
            'n' => &["in"],
            'm' => &["ian"],
            ';' => &["ing"],
            _ => &[],
        },
        ShuangpinScheme::Sogou => match key {
            'a' => &["a"],
            'o' => &["o", "uo"],
            'e' => &["e"],
            'i' => &["i"],
            'u' => &["u"],
            'v' => &["ui"],
            'q' => &["iu"],
            'w' => &["ia", "ua"],
            'r' => &["uan", "er"],
            't' => &["ue", "ve"],
            'y' => &["uai", "v"],
            'p' => &["un"],
            's' => &["ong", "iong"],
            'd' => &["iang", "uang"],
            'f' => &["en"],
            'g' => &["eng"],
            'h' => &["ang"],
            'j' => &["an"],
            'k' => &["ao"],
            'l' => &["ai"],
            'z' => &["ei"],
            'x' => &["ie"],
            'c' => &["iao"],
            'b' => &["ou"],
            'n' => &["in"],
            'm' => &["ian"],
            ';' => &["ing"],
            _ => &[],
        },
    }
}

fn shuangpin_zero_initial(scheme: ShuangpinScheme, first: char, second: char) -> Option<&'static str> {
    match scheme {
        ShuangpinScheme::Full => None,
        ShuangpinScheme::Xiaohe | ShuangpinScheme::Ziranma => match (first, second) {
            ('a', 'a') => Some("a"),
            ('a', 'i') => Some("ai"),
            ('a', 'n') => Some("an"),
            ('a', 'h') => Some("ang"),
            ('a', 'o') => Some("ao"),
            ('e', 'e') => Some("e"),
            ('e', 'i') => Some("ei"),
            ('e', 'n') => Some("en"),
            ('e', 'g') => Some("eng"),
            ('e', 'r') => Some("er"),
            ('o', 'o') => Some("o"),
            ('o', 'u') => Some("ou"),
            ('o', 'r') if scheme == ShuangpinScheme::Ziranma => Some("er"),
            _ => None,
        },
        ShuangpinScheme::Microsoft | ShuangpinScheme::Sogou => match (first, second) {
            ('o', 'a') => Some("a"),
            ('o', 'l') => Some("ai"),
            ('o', 'j') => Some("an"),
            ('o', 'h') => Some("ang"),
            ('o', 'k') => Some("ao"),
            ('o', 'e') => Some("e"),
            ('o', 'z') => Some("ei"),
            ('o', 'f') => Some("en"),
            ('o', 'g') => Some("eng"),
            ('o', 'r') => Some("er"),
            ('o', 'o') => Some("o"),
            ('o', 'b') => Some("ou"),
            _ => None,
        },
    }
}

/// 将双拼按键对 (first, second) 解码为所有匹配的合法全拼单音节
pub fn shuangpin_syllables_for_pair(
    scheme: ShuangpinScheme,
    first: char,
    second: char,
) -> Vec<&'static str> {
    let mut out = Vec::new();
    if let Some(zero) = shuangpin_zero_initial(scheme, first, second) {
        out.push(zero);
    }

    let initials = shuangpin_initials_for_key(scheme, first);
    let finals = shuangpin_finals_for_key(scheme, second);
    let mut buf = [0u8; 8];
    for &init in initials {
        if matches!(init, "a" | "e" | "o") {
            continue;
        }
        for &fin in finals {
            let total_len = init.len() + fin.len();
            if total_len > buf.len() {
                continue;
            }
            buf[..init.len()].copy_from_slice(init.as_bytes());
            buf[init.len()..total_len].copy_from_slice(fin.as_bytes());
            if let Ok(cand) = std::str::from_utf8(&buf[..total_len]) {
                if let Some(valid) = find_valid_syllable(cand) {
                    let canon = match valid {
                        "lue" => "lve",
                        "nue" => "nve",
                        _ => valid,
                    };
                    if !out.contains(&canon) {
                        out.push(canon);
                    }
                } else if let Some(alias) = resolve_alias_syllable(cand) {
                    if !out.contains(&alias) {
                        out.push(alias);
                    }
                }
            }
        }
    }
    out
}

/// 为双拼输入串构建音节 DAG
pub fn build_shuangpin_dag_with_boundaries<'a>(
    letters: &'a str,
    forced_boundaries: &[bool],
    scheme: ShuangpinScheme,
    allow_tail_initial: bool,
) -> Vec<Vec<SyllableEdge<'a>>> {
    let n = letters.len();
    let mut adj = vec![Vec::new(); n];
    if n == 0 || !letters.is_ascii() || scheme == ShuangpinScheme::Full {
        return adj;
    }

    let bytes = letters.as_bytes();
    for start in 0..n {
        let c1 = bytes[start] as char;
        let has_pair = start + 2 <= n && !forced_boundaries.get(start + 1).copied().unwrap_or(false);
        if has_pair {
            let c2 = bytes[start + 1] as char;
            for syl in shuangpin_syllables_for_pair(scheme, c1, c2) {
                adj[start].push(SyllableEdge {
                    start,
                    end: start + 2,
                    text: &letters[start..start + 2],
                    resolved: syl,
                    kind: SegmentKind::Exact,
                });
            }
        }

        let is_tail_single = allow_tail_initial && start + 1 == n;
        let has_explicit_sep = forced_boundaries.get(start + 1).copied().unwrap_or(false);
        if is_tail_single || has_explicit_sep {
            for &init in shuangpin_initials_for_key(scheme, c1) {
                adj[start].push(SyllableEdge {
                    start,
                    end: start + 1,
                    text: &letters[start..start + 1],
                    resolved: init,
                    kind: SegmentKind::Initial,
                });
            }
        }
    }

    adj
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn validates_standard_syllables() {
        assert!(is_valid_syllable("xiao"));
        assert!(is_valid_syllable("xiong"));
        assert!(is_valid_syllable("zhuang"));
        assert!(is_valid_syllable("er"));
        assert!(!is_valid_syllable("zh"));
        assert!(!is_valid_syllable("xio"));
    }

    #[test]
    fn prefix_matching_works() {
        assert!(is_syllable_prefix("zh"));
        assert!(is_syllable_prefix("xio"));
        assert!(!is_syllable_prefix("xq"));
        let matches = matching_syllables("xio");
        assert_eq!(matches, vec!["xiong"]);
    }

    #[test]
    fn builds_dag_with_ambiguous_boundaries() {
        let dag = build_chunk_dag("changan", true);
        // 位置 0 既可以切出 "chang"，也可以切出 "chan"、"cha"、"ch"
        let starts: Vec<&str> = dag[0].iter().map(|e| e.text).collect();
        assert!(starts.contains(&"chang"));
        assert!(starts.contains(&"chan"));
        assert!(starts.contains(&"cha"));
        assert!(starts.contains(&"ch"));
    }

    #[test]
    fn generates_fuzzy_and_typo_variants() {
        let cfg = FuzzyConfig::default();
        assert!(fuzzy_syllable_variants("si", &cfg).contains(&"shi"));
        assert!(fuzzy_syllable_variants("zong", &cfg).contains(&"zhong"));
        assert!(fuzzy_syllable_variants("min", &cfg).contains(&"ming"));
        assert!(fuzzy_syllable_variants("jing", &cfg).contains(&"jin"));
        assert!(!fuzzy_syllable_variants("ni", &cfg).contains(&"li"));

        let mut nl_cfg = cfg;
        nl_cfg.n_l = true;
        assert!(fuzzy_syllable_variants("ni", &nl_cfg).contains(&"li"));

        assert!(find_typo_syllables("zhogn").contains(&"zhong"));
        assert!(find_typo_syllables("xioa").contains(&"xiao"));
        assert!(find_typo_syllables("tina").contains(&"tian"));
        assert!(find_typo_syllables("jnig").contains(&"jing"));
        assert!(find_typo_syllables("xiao").is_empty());
    }

    #[test]
    fn decodes_all_valid_syllables_in_all_shuangpin_schemes() {
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Xiaohe, 'x', 'n'), vec!["xiao"]);
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Xiaohe, 'v', 's'), vec!["zhong"]);
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Xiaohe, 'u', 'l'), vec!["shuang"]);
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Xiaohe, 'a', 'h'), vec!["ang"]);
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Ziranma, 'x', 'c'), vec!["xiao"]);
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Ziranma, 'y', 'y'), vec!["ying"]);
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Ziranma, 'y', 'p'), vec!["yun"]);
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Microsoft, 'b', ';'), vec!["bing"]);
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Microsoft, 'o', 'l'), vec!["ai"]);
        assert_eq!(shuangpin_syllables_for_pair(ShuangpinScheme::Sogou, 'l', 't'), vec!["lve"]);

        // 验证 4 种双拼方案都能完整覆盖 VALID_SYLLABLES 中的所有合法音节
        for scheme in [
            ShuangpinScheme::Xiaohe,
            ShuangpinScheme::Ziranma,
            ShuangpinScheme::Microsoft,
            ShuangpinScheme::Sogou,
        ] {
            let mut key_pool: Vec<char> = ('a'..='z').collect();
            if scheme.uses_semicolon() {
                key_pool.push(';');
            }
            for &syl in VALID_SYLLABLES {
                // lue/lve、nue/nve 等价，任一能打出即可
                let mut found = false;
                for &k1 in &key_pool {
                    for &k2 in &key_pool {
                        let decoded = shuangpin_syllables_for_pair(scheme, k1, k2);
                        if decoded.contains(&syl)
                            || (syl == "lue" && decoded.contains(&"lve"))
                            || (syl == "nue" && decoded.contains(&"nve"))
                            || (syl == "lve" && decoded.contains(&"lue"))
                            || (syl == "nve" && decoded.contains(&"nue"))
                        {
                            found = true;
                            break;
                        }
                    }
                    if found {
                        break;
                    }
                }
                assert!(found, "scheme {scheme:?} missing mapping for syllable `{syl}`");
            }
        }
    }
}
