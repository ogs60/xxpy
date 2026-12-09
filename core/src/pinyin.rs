//! 拼音音节表与输入串切分图（DAG）构建

/// 音节片段匹配类型
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SegmentKind {
    /// 完整合法拼音音节（如 "xiao", "xian", "zh" 不属于完整音节）
    Exact,
    /// 末尾未输入完成的音节前缀（如输入 "pin y" 中的 "y"，或 "zh"）
    Prefix,
    /// 声母简拼（如 "z" -> zhong/zai/...，"zh" -> zhong/zhe/...）
    Initial,
}

/// 切分图中的一条音节边（对应原始 chunk 内的字节区间）
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SyllableEdge<'a> {
    pub start: usize,
    pub end: usize,
    pub text: &'a str,
    pub kind: SegmentKind,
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

/// 将输入拼写中的 `nue`/`lue`（及 `ü` 变体）归一化为词库统一键 `nve`/`lve`/`nv`/`lv`
pub fn canonicalize_syllable(syl: &str) -> &str {
    match syl {
        "nue" | "nüe" => "nve",
        "lue" | "lüe" => "lve",
        "nü" => "nv",
        "lü" => "lv",
        _ => syl,
    }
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

            if is_valid_syllable(slice) {
                adj[start].push(SyllableEdge {
                    start,
                    end,
                    text: slice,
                    kind: SegmentKind::Exact,
                });
            } else if allow_tail_prefix && end == n && is_syllable_prefix(slice) {
                adj[start].push(SyllableEdge {
                    start,
                    end,
                    text: slice,
                    kind: SegmentKind::Prefix,
                });
            }

            // 声母简拼边（仅在非完整音节或单字母时补充，支持 zg / xxpy / nh 等简拼）
            if len <= 2 && is_valid_initial(slice) && !is_valid_syllable(slice) {
                adj[start].push(SyllableEdge {
                    start,
                    end,
                    text: slice,
                    kind: SegmentKind::Initial,
                });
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
}
