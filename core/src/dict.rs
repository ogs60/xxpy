//! 词库存储、检索与用户词频自学习模块

use std::borrow::Cow;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::Path;

use crate::pinyin::{canonicalize_syllable, syllable_initial_char};

/// 默认内置基础词库
const STARTER_DICT_TSV: &str = include_str!("../dicts/starter.tsv");

/// 单个词条
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DictEntry {
    pub word: String,
    pub pinyin: String,
    pub syllable_count: usize,
    pub freq: u32,
}

/// 联想词条目（用于上屏后下一词联想 & 打字补全联想）
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AssocEntry {
    pub word: String,
    pub pinyin: String,
    pub freq: u32,
}

/// 内存词典（支持全拼精准检索、声母简拼检索、用户历史词库与联想索引）
#[derive(Debug, Default)]
pub struct Dictionary {
    /// Key: 空格分隔的完整拼音，如 "xiao xiong"
    exact_map: HashMap<String, Vec<DictEntry>>,
    /// Key: 连续首字母简拼（仅多字词），如 "xx" -> "小熊"
    initial_map: HashMap<String, Vec<DictEntry>>,
    /// 用户历史/自造词全拼索引（优先于静态词库）
    user_exact: HashMap<String, Vec<DictEntry>>,
    /// 用户历史/自造词简拼索引（例如刚打过 "晓" + "璇"，打 "xx" 可直出 "晓璇"）
    user_initial: HashMap<String, Vec<DictEntry>>,
    /// 基于多字词前缀拆分的静态下一词联想索引，如 "今天" -> ["是", "晚上", "下午"...]
    assoc_map: HashMap<String, Vec<AssocEntry>>,
    /// 用户连续上屏上下文二元联想，如 "晓璇" -> ["你好", ...]
    user_next_map: HashMap<String, Vec<AssocEntry>>,
    /// 用户记录递增序号，保证最近使用优先
    user_seq: u32,
}

impl Dictionary {
    /// 创建并加载内置默认词库
    pub fn with_starter_dict() -> Self {
        let mut dict = Self::default();
        dict.load_tsv_str(STARTER_DICT_TSV);
        dict
    }

    /// 从外部 TSV 文件加载并合并词条
    pub fn load_tsv_file<P: AsRef<Path>>(&mut self, path: P) -> std::io::Result<usize> {
        let content = fs::read_to_string(path)?;
        Ok(self.load_tsv_str(&content))
    }

    /// 解析 TSV 文本（`词条\t拼音\t词频`）并建立索引，返回加载的词条数
    pub fn load_tsv_str(&mut self, content: &str) -> usize {
        let mut count = 0;
        for raw_line in content.lines() {
            let line = raw_line.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let mut parts = line.split('\t');
            let Some(word) = parts.next().map(str::trim).filter(|s| !s.is_empty()) else {
                continue;
            };
            let Some(pinyin_raw) = parts.next().map(str::trim).filter(|s| !s.is_empty()) else {
                continue;
            };
            let freq: u32 = parts
                .next()
                .and_then(|s| s.trim().parse::<u32>().ok())
                .unwrap_or(10_000);

            let normalized_pinyin = normalize_pinyin_key(pinyin_raw);
            if normalized_pinyin.is_empty() {
                continue;
            }
            self.push_entry_raw(word.to_string(), normalized_pinyin, freq);
            count += 1;
        }
        self.sort_buckets();
        count
    }

    /// 插入或更新单个词条（如果词条与拼音已存在则更新为更高词频）
    pub fn insert_entry(&mut self, word: String, pinyin: String, freq: u32) {
        let normalized = normalize_pinyin_key(&pinyin);
        if normalized.is_empty() {
            return;
        }
        self.push_entry_raw(word, normalized, freq);
        self.sort_buckets();
    }

    fn push_entry_raw(&mut self, word: String, pinyin: String, freq: u32) {
        let syllables: Vec<&str> = pinyin.split(' ').filter(|s| !s.is_empty()).collect();
        let syllable_count = syllables.len();
        if syllable_count == 0 {
            return;
        }
        let mut initials = String::with_capacity(syllable_count);
        for &syl in &syllables {
            if let Some(ch) = syllable_initial_char(syl) {
                initials.push(ch);
            }
        }

        // 从高频多字词构建前缀联想索引（例如 "今天天气" -> "今天" 联想 "天气"）
        if syllable_count >= 2 && freq >= 500 {
            let chars: Vec<char> = word.chars().collect();
            if chars.len() == syllable_count {
                for split in [1usize, 2usize] {
                    if chars.len() > split {
                        let prefix: String = chars[..split].iter().collect();
                        let suffix: String = chars[split..].iter().collect();
                        let suffix_pinyin = syllables[split..].join(" ");
                        self.assoc_map.entry(prefix).or_default().push(AssocEntry {
                            word: suffix,
                            pinyin: suffix_pinyin,
                            freq,
                        });
                    }
                }
            }
        }

        let entry = DictEntry {
            word,
            pinyin: pinyin.clone(),
            syllable_count,
            freq,
        };

        // 为 2 字及以上的词条建立声母简拼索引
        if syllable_count >= 2 && initials.len() == syllable_count {
            self.initial_map.entry(initials).or_default().push(entry.clone());
        }

        self.exact_map.entry(pinyin).or_default().push(entry);
    }

    /// 用户确认上屏或连续单字成词后，记入用户历史词库（同时更新全拼与简拼索引）
    pub fn boost_word(&mut self, word: &str, pinyin: &str, delta: u32) {
        let key = normalize_pinyin_key(pinyin);
        if key.is_empty() || word.is_empty() {
            return;
        }
        let mut syllable_count = 0usize;
        let mut initials = String::new();
        for syl in key.split(' ').filter(|s| !s.is_empty()) {
            syllable_count += 1;
            if let Some(ch) = syllable_initial_char(syl) {
                initials.push(ch);
            }
        }
        if syllable_count == 0 {
            return;
        }

        self.user_seq = self.user_seq.saturating_add(delta.max(1));
        let user_freq = 100_000_000_u32.saturating_add(self.user_seq);

        Self::upsert_user_bucket(&mut self.user_exact, key.clone(), word, &key, syllable_count, user_freq);

        if syllable_count >= 2 && initials.len() == syllable_count {
            Self::upsert_user_bucket(&mut self.user_initial, initials, word, &key, syllable_count, user_freq);
        }
    }

    fn upsert_user_bucket(
        map: &mut HashMap<String, Vec<DictEntry>>,
        bucket_key: String,
        word: &str,
        full_pinyin: &str,
        syllable_count: usize,
        user_freq: u32,
    ) {
        let bucket = map.entry(bucket_key).or_default();
        if let Some(existing) = bucket.iter_mut().find(|e| e.word == word && e.pinyin == full_pinyin) {
            existing.freq = existing.freq.max(user_freq);
        } else {
            bucket.push(DictEntry {
                word: word.to_string(),
                pinyin: full_pinyin.to_string(),
                syllable_count,
                freq: user_freq,
            });
        }
        bucket.sort_by(|a, b| b.freq.cmp(&a.freq).then_with(|| a.word.cmp(&b.word)));
    }

    /// 加载持久化用户词库 TSV（`词条\t拼音\t权重`）
    pub fn load_user_dict_file<P: AsRef<Path>>(&mut self, path: P) -> std::io::Result<usize> {
        let content = fs::read_to_string(path)?;
        let mut count = 0;
        for raw_line in content.lines() {
            let line = raw_line.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let mut parts = line.split('\t');
            let Some(word) = parts.next().map(str::trim).filter(|s| !s.is_empty()) else {
                continue;
            };
            let Some(pinyin_raw) = parts.next().map(str::trim).filter(|s| !s.is_empty()) else {
                continue;
            };
            let key = normalize_pinyin_key(pinyin_raw);
            if key.is_empty() {
                continue;
            }
            let freq: u32 = parts
                .next()
                .and_then(|s| s.trim().parse::<u32>().ok())
                .unwrap_or(100_000_001);
            if freq > 100_000_000 {
                self.user_seq = self.user_seq.max(freq - 100_000_000);
            }
            let mut syllable_count = 0usize;
            let mut initials = String::new();
            for syl in key.split(' ').filter(|s| !s.is_empty()) {
                syllable_count += 1;
                if let Some(ch) = syllable_initial_char(syl) {
                    initials.push(ch);
                }
            }
            if syllable_count == 0 {
                continue;
            }
            Self::upsert_user_bucket(&mut self.user_exact, key.clone(), word, &key, syllable_count, freq);
            if syllable_count >= 2 && initials.len() == syllable_count {
                Self::upsert_user_bucket(&mut self.user_initial, initials, word, &key, syllable_count, freq);
            }
            count += 1;
        }
        Ok(count)
    }

    /// 将用户历史/自造词保存为 TSV 文件
    pub fn save_user_dict_file<P: AsRef<Path>>(&self, path: P) -> std::io::Result<()> {
        let path_ref = path.as_ref();
        if let Some(parent) = path_ref.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)?;
            }
        }
        let mut all_entries: Vec<&DictEntry> = self.user_exact.values().flatten().collect();
        all_entries.sort_by(|a, b| b.freq.cmp(&a.freq).then_with(|| a.word.cmp(&b.word)));
        let mut buf = String::from("# XiaoXiong Pinyin user history dictionary\n");
        for entry in all_entries {
            buf.push_str(&format!("{}\t{}\t{}\n", entry.word, entry.pinyin, entry.freq));
        }
        fs::write(path_ref, buf)
    }

    /// 记录用户连续上屏的上下文二元联想（上屏 `prev_word` 后接着上屏 `next_word`）
    pub fn record_next_word(&mut self, prev_word: &str, next_word: &str, next_pinyin: &str) {
        let next_py = normalize_pinyin_key(next_pinyin);
        if prev_word.is_empty() || next_word.is_empty() || next_py.is_empty() {
            return;
        }
        self.user_seq = self.user_seq.saturating_add(1);
        let user_freq = 100_000_000_u32.saturating_add(self.user_seq);
        let bucket = self.user_next_map.entry(prev_word.to_string()).or_default();
        if let Some(existing) = bucket.iter_mut().find(|e| e.word == next_word) {
            existing.freq = existing.freq.max(user_freq);
        } else {
            bucket.push(AssocEntry {
                word: next_word.to_string(),
                pinyin: next_py,
                freq: user_freq,
            });
        }
        bucket.sort_by(|a, b| b.freq.cmp(&a.freq).then_with(|| a.word.cmp(&b.word)));
        if bucket.len() > 16 {
            bucket.truncate(16);
        }
    }

    /// 根据刚上屏的字词查询后续联想词（用户上下文习惯优先，其次静态高频词组拆解）
    pub fn lookup_associations(&self, prev_word: &str, limit: usize) -> Vec<AssocEntry> {
        let mut out = Vec::new();
        let mut seen = HashSet::new();
        if let Some(u) = self.user_next_map.get(prev_word) {
            for item in u {
                if out.len() >= limit {
                    return out;
                }
                if seen.insert(item.word.as_str()) {
                    out.push(item.clone());
                }
            }
        }
        if let Some(base) = self.assoc_map.get(prev_word) {
            for item in base {
                if out.len() >= limit {
                    return out;
                }
                if seen.insert(item.word.as_str()) {
                    out.push(item.clone());
                }
            }
        }
        out
    }

    /// 精准查询完整拼音串（优先返回用户历史记录，再去重追加静态词库）
    pub fn lookup_exact(&self, pinyin_key: &str) -> Vec<DictEntry> {
        let key = canonicalize_lookup_key(pinyin_key);
        merge_buckets(
            self.user_exact.get(key.as_ref()),
            self.exact_map.get(key.as_ref()),
        )
    }

    /// 查询声母简拼（优先返回用户历史记录，再去重追加静态词库）
    pub fn lookup_initials(&self, initials: &str) -> Vec<DictEntry> {
        merge_buckets(self.user_initial.get(initials), self.initial_map.get(initials))
    }

    /// 返回当前已索引的精准词条总数
    pub fn total_entries(&self) -> usize {
        self.exact_map.values().map(Vec::len).sum()
    }

    fn sort_buckets(&mut self) {
        for bucket in self.exact_map.values_mut() {
            if bucket.len() > 1 {
                bucket.sort_by(|a, b| a.word.cmp(&b.word).then_with(|| b.freq.cmp(&a.freq)));
                bucket.dedup_by(|a, b| a.word == b.word);
                bucket.sort_by(|a, b| b.freq.cmp(&a.freq).then_with(|| a.word.cmp(&b.word)));
            }
        }
        for bucket in self.initial_map.values_mut() {
            if bucket.len() > 1 {
                bucket.sort_by(|a, b| a.word.cmp(&b.word).then_with(|| b.freq.cmp(&a.freq)));
                bucket.dedup_by(|a, b| a.word == b.word);
                bucket.sort_by(|a, b| b.freq.cmp(&a.freq).then_with(|| a.word.cmp(&b.word)));
                if bucket.len() > 50 {
                    bucket.truncate(50);
                }
            }
        }
        for bucket in self.assoc_map.values_mut() {
            if bucket.len() > 1 {
                bucket.sort_by(|a, b| a.word.cmp(&b.word).then_with(|| b.freq.cmp(&a.freq)));
                bucket.dedup_by(|a, b| a.word == b.word);
                bucket.sort_by(|a, b| b.freq.cmp(&a.freq).then_with(|| a.word.cmp(&b.word)));
                if bucket.len() > 10 {
                    bucket.truncate(10);
                }
            }
        }
    }
}

fn merge_buckets(
    user: Option<&Vec<DictEntry>>,
    base: Option<&Vec<DictEntry>>,
) -> Vec<DictEntry> {
    let mut out = Vec::new();
    let mut seen = HashSet::new();
    if let Some(u) = user {
        for entry in u {
            if seen.insert(entry.word.as_str()) {
                out.push(entry.clone());
            }
        }
    }
    if let Some(b) = base {
        for entry in b {
            if seen.insert(entry.word.as_str()) {
                out.push(entry.clone());
            }
        }
    }
    out
}

fn normalize_pinyin_key(raw: &str) -> String {
    let mut out = String::with_capacity(raw.len());
    for (i, part) in raw.split_whitespace().enumerate() {
        if i > 0 {
            out.push(' ');
        }
        let lower = part.to_ascii_lowercase();
        out.push_str(canonicalize_syllable(&lower));
    }
    out
}

fn canonicalize_lookup_key(key: &str) -> Cow<'_, str> {
    if key.bytes().all(|b| b.is_ascii_lowercase() || b == b' ')
        && !key.contains("nue")
        && !key.contains("lue")
    {
        return Cow::Borrowed(key);
    }
    Cow::Owned(normalize_pinyin_key(key))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn starter_dict_loads_and_looks_up() {
        let dict = Dictionary::with_starter_dict();
        assert!(dict.total_entries() > 100);
        let res = dict.lookup_exact("xiao xiong");
        assert_eq!(res.first().map(|e| e.word.as_str()), Some("小熊"));

        let init_res = dict.lookup_initials("xxpy");
        assert!(init_res.iter().any(|e| e.word == "小熊拼音"));
    }

    #[test]
    fn boost_word_updates_ranking() {
        let mut dict = Dictionary::default();
        dict.load_tsv_str("西安\txi an\t50000\n洗按\txi an\t40000\n");
        dict.boost_word("洗按", "xi an", 30000);
        let res = dict.lookup_exact("xi an");
        assert_eq!(res[0].word, "洗按");
    }

    #[test]
    fn normalizes_nue_and_lue_with_nve_and_lve() {
        let mut dict = Dictionary::default();
        dict.load_tsv_str("虐\tnve\t30741\n自虐\tzi nve\t15440\n略\tlve\t301716\n策略\tce lve\t500386\n");

        assert_eq!(dict.lookup_exact("nue").first().map(|e| e.word.as_str()), Some("虐"));
        assert_eq!(dict.lookup_exact("nve").first().map(|e| e.word.as_str()), Some("虐"));
        assert_eq!(dict.lookup_exact("zi nue").first().map(|e| e.word.as_str()), Some("自虐"));
        assert_eq!(dict.lookup_exact("lue").first().map(|e| e.word.as_str()), Some("略"));
        assert_eq!(dict.lookup_exact("ce lue").first().map(|e| e.word.as_str()), Some("策略"));
    }
}
