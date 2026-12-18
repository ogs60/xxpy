//! 词库存储、检索与用户词频自学习模块

use std::borrow::Cow;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};

static TMP_WRITE_SEQ: AtomicU64 = AtomicU64::new(1);

use crate::pinyin::{canonicalize_syllable, syllable_initial_char};

/// 默认内置基础词库
const STARTER_DICT_TSV: &str = include_str!("../dicts/starter.tsv");
/// 默认内置高频英文混输词表
const ENGLISH_DICT_TSV: &str = include_str!("../dicts/english.tsv");
/// 默认内置高频中文二元搭配表
const BIGRAMS_TSV: &str = include_str!("../dicts/bigrams.tsv");
/// 默认内置 u 模式拆字与笔画表
const CHAIZI_TSV: &str = include_str!("../dicts/chaizi.tsv");

/// 单个词条
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DictEntry {
    pub word: String,
    pub pinyin: String,
    pub syllable_count: usize,
    pub freq: u32,
}

/// 英文混输词条
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct EnglishEntry {
    pub word: String,
    pub freq: u32,
}

/// 联想词条目（用于上屏后下一词联想 & 打字补全联想）
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AssocEntry {
    pub word: String,
    pub pinyin: String,
    pub freq: u32,
}

/// 用户自定义快捷短语条目（如 `yx=1,carl@example.com`）
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CustomPhrase {
    pub text: String,
    /// 期望展示位次（1-based，默认 2）
    pub position: usize,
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
    /// 英文混输词典（Key 为小写形式）
    english_map: HashMap<String, Vec<EnglishEntry>>,
    /// 紧凑二元转移权重表（Key 为 FNV-1a(prev, next)，用于 Viterbi 整句搭配评分）
    bigram_map: HashMap<u64, u32>,
    /// 单字最高词频读音反查表（供 u 模式拆字后标出正确拼音）
    char_pinyin: HashMap<char, (String, u32)>,
    /// u 模式拆字顺序索引（Key: "xiao da" 或笔画 "h s h"）
    chaizi_exact: HashMap<String, Vec<(String, u32)>>,
    /// u 模式拆字无序部件索引（Key: 排序后的部件拼音串，如 "da xiao" -> "尖"）
    chaizi_bag: HashMap<String, Vec<(String, u32)>>,
    /// 用户自定义快捷短语（Key: 小写简码）
    custom_phrases: HashMap<String, Vec<CustomPhrase>>,
    /// 用户记录递增序号，保证最近使用优先
    user_seq: u32,
}

impl Dictionary {
    /// 创建并加载内置默认词库（含基础汉字、英文混输词表、二元搭配与 u 拆字表）
    pub fn with_starter_dict() -> Self {
        let mut dict = Self::default();
        dict.load_tsv_str(STARTER_DICT_TSV);
        dict.load_english_str(ENGLISH_DICT_TSV);
        dict.load_bigrams_str(BIGRAMS_TSV);
        dict.load_chaizi_str(CHAIZI_TSV);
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

        // 从高频多字词构建前缀联想索引与二元搭配得分（例如 "今天天气" -> "今天" -> "天气"）
        if syllable_count >= 2 && freq >= 500 {
            let mut char_bounds: [usize; 8] = [0; 8];
            let mut char_count = 0usize;
            for (idx, _) in word.char_indices() {
                if char_count < 8 {
                    char_bounds[char_count] = idx;
                }
                char_count += 1;
            }
            if char_count == syllable_count && char_count <= 7 {
                for split in [1usize, 2usize] {
                    if char_count > split {
                        let byte_split = char_bounds[split];
                        let prefix = word[..byte_split].to_string();
                        let suffix = word[byte_split..].to_string();
                        let suffix_pinyin = syllables[split..].join(" ");
                        self.assoc_map.entry(prefix).or_default().push(AssocEntry {
                            word: suffix,
                            pinyin: suffix_pinyin,
                            freq,
                        });
                    }
                }
                if char_count >= 3 && freq >= 1_000 {
                    for split in [1usize, 2usize, 3usize] {
                        if char_count > split {
                            let byte_split = char_bounds[split];
                            self.insert_bigram(&word[..byte_split], &word[byte_split..], freq);
                        }
                    }
                }
            }
        }

        // 记录单字最高频读音，用于 u 模式拆字反查拼音
        if syllable_count == 1 {
            let mut chars = word.chars();
            if let (Some(ch), None) = (chars.next(), chars.next()) {
                match self.char_pinyin.get_mut(&ch) {
                    Some((py, best_freq)) => {
                        if freq > *best_freq {
                            *py = pinyin.clone();
                            *best_freq = freq;
                        }
                    }
                    None => {
                        self.char_pinyin.insert(ch, (pinyin.clone(), freq));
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
        if key.is_empty() || word.is_empty() || word.bytes().any(|b| b.is_ascii()) {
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

    /// 解析用户历史词库 TSV 行（`词条\t拼音\t权重`）
    fn parse_user_dict_line(raw_line: &str) -> Option<(String, String, usize, String, u32)> {
        let line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') {
            return None;
        }
        let mut parts = line.split('\t');
        let word = parts.next().map(str::trim).filter(|s| !s.is_empty())?;
        if word.bytes().any(|b| b.is_ascii()) {
            return None;
        }
        let pinyin_raw = parts.next().map(str::trim).filter(|s| !s.is_empty())?;
        let key = normalize_pinyin_key(pinyin_raw);
        if key.is_empty() {
            return None;
        }
        let freq: u32 = parts
            .next()
            .and_then(|s| s.trim().parse::<u32>().ok())
            .unwrap_or(100_000_001);
        let mut syllable_count = 0usize;
        let mut initials = String::new();
        for syl in key.split(' ').filter(|s| !s.is_empty()) {
            syllable_count += 1;
            if let Some(ch) = syllable_initial_char(syl) {
                initials.push(ch);
            }
        }
        if syllable_count == 0 {
            return None;
        }
        Some((word.to_string(), key, syllable_count, initials, freq))
    }

    /// 加载持久化用户词库 TSV（`词条\t拼音\t权重`）
    pub fn load_user_dict_file<P: AsRef<Path>>(&mut self, path: P) -> std::io::Result<usize> {
        Ok(self.load_user_dict_file_checked(path)?.0)
    }

    /// 加载持久化用户词库并返回 `(加载条数, 是否存在被过滤的非法/污染条目)`
    pub(crate) fn load_user_dict_file_checked<P: AsRef<Path>>(
        &mut self,
        path: P,
    ) -> std::io::Result<(usize, bool)> {
        let content = fs::read_to_string(path)?;
        let mut count = 0;
        let mut had_dirty = false;
        for raw_line in content.lines() {
            let trimmed = raw_line.trim();
            if trimmed.is_empty() || trimmed.starts_with('#') {
                continue;
            }
            let Some((word, key, syllable_count, initials, freq)) =
                Self::parse_user_dict_line(raw_line)
            else {
                had_dirty = true;
                continue;
            };
            if freq > 100_000_000 {
                self.user_seq = self.user_seq.max(freq - 100_000_000);
            }
            Self::upsert_user_bucket(&mut self.user_exact, key.clone(), &word, &key, syllable_count, freq);
            if syllable_count >= 2 && initials.len() == syllable_count {
                Self::upsert_user_bucket(&mut self.user_initial, initials, &word, &key, syllable_count, freq);
            }
            count += 1;
        }
        Ok((count, had_dirty))
    }

    /// 将用户历史/自造词与磁盘现有内容合并后原子写入 TSV 文件，防止多进程互相覆盖
    pub fn save_user_dict_file<P: AsRef<Path>>(&self, path: P) -> std::io::Result<()> {
        let path_ref = path.as_ref();
        if let Some(parent) = path_ref.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)?;
            }
        }

        // 先合并磁盘上可能由其他进程写入的新词条（同词条取更高权重）
        let mut merged: HashMap<(String, String), u32> = HashMap::new();
        if let Ok(existing) = fs::read_to_string(path_ref) {
            for raw_line in existing.lines() {
                if let Some((word, key, _, _, freq)) = Self::parse_user_dict_line(raw_line) {
                    merged
                        .entry((word, key))
                        .and_modify(|f| *f = (*f).max(freq))
                        .or_insert(freq);
                }
            }
        }
        for entry in self.user_exact.values().flatten() {
            merged
                .entry((entry.word.clone(), entry.pinyin.clone()))
                .and_modify(|f| *f = (*f).max(entry.freq))
                .or_insert(entry.freq);
        }

        let mut all_entries: Vec<(String, String, u32)> = merged
            .into_iter()
            .map(|((word, pinyin), freq)| (word, pinyin, freq))
            .collect();
        all_entries.sort_by(|a, b| b.2.cmp(&a.2).then_with(|| a.0.cmp(&b.0)).then_with(|| a.1.cmp(&b.1)));

        let mut buf = String::from("# XiaoXiong Pinyin user history dictionary\n");
        for (word, pinyin, freq) in all_entries {
            buf.push_str(&format!("{word}\t{pinyin}\t{freq}\n"));
        }

        let seq = TMP_WRITE_SEQ.fetch_add(1, Ordering::Relaxed);
        let file_name = path_ref
            .file_name()
            .and_then(|n| n.to_str())
            .unwrap_or("user.tsv");
        let tmp_name = format!("{file_name}.tmp.{}.{seq}", std::process::id());
        let tmp_path = path_ref.with_file_name(tmp_name);
        fs::write(&tmp_path, buf)?;

        let mut last_err = None;
        for attempt in 0..3 {
            match fs::rename(&tmp_path, path_ref) {
                Ok(()) => return Ok(()),
                Err(err) => {
                    last_err = Some(err);
                    if attempt < 2 {
                        std::thread::sleep(std::time::Duration::from_millis(2));
                    }
                }
            }
        }
        let _ = fs::remove_file(&tmp_path);
        Err(last_err.unwrap_or_else(|| std::io::Error::other("rename failed")))
    }

    /// 记录用户连续上屏的上下文二元联想（上屏 `prev_word` 后接着上屏 `next_word`）
    pub fn record_next_word(&mut self, prev_word: &str, next_word: &str, next_pinyin: &str) {
        let next_py = normalize_pinyin_key(next_pinyin);
        if prev_word.is_empty()
            || next_word.is_empty()
            || next_py.is_empty()
            || prev_word.bytes().any(|b| b.is_ascii())
            || next_word.bytes().any(|b| b.is_ascii())
        {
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

    /// 加载英文混输词表（`单词\t词频`）
    pub fn load_english_str(&mut self, content: &str) -> usize {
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
            let freq: u32 = parts
                .next()
                .and_then(|s| s.trim().parse::<u32>().ok())
                .unwrap_or(50_000);
            let key = word.to_ascii_lowercase();
            let bucket = self.english_map.entry(key).or_default();
            if let Some(existing) = bucket.iter_mut().find(|e| e.word == word) {
                existing.freq = existing.freq.max(freq);
            } else {
                bucket.push(EnglishEntry {
                    word: word.to_string(),
                    freq,
                });
            }
            count += 1;
        }
        for bucket in self.english_map.values_mut() {
            bucket.sort_by(|a, b| b.freq.cmp(&a.freq).then_with(|| a.word.cmp(&b.word)));
        }
        count
    }

    /// 加载二元搭配权重表（`前词\t后词\t权重`）
    pub fn load_bigrams_str(&mut self, content: &str) -> usize {
        let mut count = 0;
        for raw_line in content.lines() {
            let line = raw_line.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let mut parts = line.split('\t');
            let Some(prev) = parts.next().map(str::trim).filter(|s| !s.is_empty()) else {
                continue;
            };
            let Some(next) = parts.next().map(str::trim).filter(|s| !s.is_empty()) else {
                continue;
            };
            let weight: u32 = parts
                .next()
                .and_then(|s| s.trim().parse::<u32>().ok())
                .unwrap_or(50_000);
            self.insert_bigram(prev, next, weight);
            count += 1;
        }
        count
    }

    fn insert_bigram(&mut self, prev: &str, next: &str, weight: u32) {
        if prev.is_empty() || next.is_empty() {
            return;
        }
        let h = bigram_hash(prev, next);
        let entry = self.bigram_map.entry(h).or_insert(0);
        if weight > *entry {
            *entry = weight;
        }
    }

    /// 计算 `prev_word -> curr_word` 的上下文转移加分（用户习惯最高优先，其次二元搭配库）
    pub fn bigram_score(&self, prev_word: &str, curr_word: &str) -> i64 {
        if prev_word.is_empty() || curr_word.is_empty() {
            return 0;
        }
        if let Some(u) = self.user_next_map.get(prev_word) {
            if u.iter().any(|e| e.word == curr_word) {
                return 42_000;
            }
        }
        if let Some(&weight) = self.bigram_map.get(&bigram_hash(prev_word, curr_word)) {
            return ((weight.max(1) as f64).ln() * 2_200.0) as i64;
        }
        0
    }

    /// 精确查询英文混输词条（按小写键匹配）
    pub fn lookup_english(&self, lower: &str) -> &[EnglishEntry] {
        self.english_map.get(lower).map(Vec::as_slice).unwrap_or(&[])
    }

    /// 加载 u 模式拆字/笔画表（`字\t空格分隔部件拼音或笔画\t权重`）
    pub fn load_chaizi_str(&mut self, content: &str) -> usize {
        let mut count = 0;
        for raw_line in content.lines() {
            let line = raw_line.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let mut parts = line.split('\t');
            let Some(ch) = parts.next().map(str::trim).filter(|s| !s.is_empty()) else {
                continue;
            };
            let Some(comp_raw) = parts.next().map(str::trim).filter(|s| !s.is_empty()) else {
                continue;
            };
            let weight: u32 = parts
                .next()
                .and_then(|s| s.trim().parse::<u32>().ok())
                .unwrap_or(90_000);

            let key = normalize_pinyin_key(comp_raw);
            if key.is_empty() {
                continue;
            }
            let is_stroke = key.split(' ').all(|t| matches!(t, "h" | "s" | "p" | "n" | "z"));

            Self::upsert_chaizi_bucket(&mut self.chaizi_exact, key.clone(), ch, weight);
            if !is_stroke {
                let mut sorted_parts: Vec<&str> = key.split(' ').collect();
                sorted_parts.sort_unstable();
                let bag_key = sorted_parts.join(" ");
                if bag_key != key {
                    Self::upsert_chaizi_bucket(&mut self.chaizi_bag, bag_key, ch, weight);
                }
            }
            count += 1;
        }
        count
    }

    fn upsert_chaizi_bucket(
        map: &mut HashMap<String, Vec<(String, u32)>>,
        key: String,
        ch: &str,
        weight: u32,
    ) {
        let bucket = map.entry(key).or_default();
        if let Some(existing) = bucket.iter_mut().find(|(w, _)| w == ch) {
            existing.1 = existing.1.max(weight);
        } else {
            bucket.push((ch.to_string(), weight));
        }
        bucket.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.cmp(&b.0)));
    }

    /// 按单字反查最常用拼音（如 "尖" -> Some("jian")）
    pub fn lookup_char_pinyin(&self, ch: &str) -> Option<&str> {
        let mut it = ch.chars();
        let (Some(c), None) = (it.next(), it.next()) else {
            return None;
        };
        self.char_pinyin.get(&c).map(|(py, _)| py.as_str())
    }

    /// 按部件拼音序列（支持顺序与无序）查询拆字候选，返回 (字, 权重)
    pub fn lookup_chaizi(&self, components: &[&str], allow_prefix: bool) -> Vec<(String, u32)> {
        if components.is_empty() {
            return Vec::new();
        }
        let ordered = components.join(" ");
        let mut sorted_parts = components.to_vec();
        sorted_parts.sort_unstable();
        let bag_key = sorted_parts.join(" ");

        let mut out: Vec<(String, u32)> = Vec::new();
        let mut seen: HashSet<String> = HashSet::new();

        if let Some(list) = self.chaizi_exact.get(&ordered) {
            for (ch, w) in list {
                if seen.insert(ch.clone()) {
                    out.push((ch.clone(), *w));
                }
            }
        }
        if let Some(list) = self.chaizi_bag.get(&bag_key) {
            for (ch, w) in list {
                if seen.insert(ch.clone()) {
                    out.push((ch.clone(), w.saturating_sub(1_000)));
                }
            }
        }
        if bag_key != ordered {
            if let Some(list) = self.chaizi_exact.get(&bag_key) {
                for (ch, w) in list {
                    if seen.insert(ch.clone()) {
                        out.push((ch.clone(), w.saturating_sub(1_000)));
                    }
                }
            }
        }

        // 若精确拆字较少且允许前缀补全（例如刚输入 udax 或 uhs），从拆字表中补充前缀匹配预览
        if allow_prefix && out.len() < 8 {
            let mut prefix_hits: Vec<(String, u32)> = Vec::new();
            let prefix_with_space = format!("{ordered} ");
            let last_comp = components[components.len() - 1];
            let head_comps = &components[..components.len() - 1];
            for (k, list) in &self.chaizi_exact {
                let ordered_match = k.starts_with(&ordered)
                    && (k.len() == ordered.len()
                        || k.starts_with(&prefix_with_space)
                        || (components.len() == 1 && k.starts_with(components[0])));
                let unordered_prefix_match = if !ordered_match && !head_comps.is_empty() {
                    let k_parts: Vec<&str> = k.split(' ').collect();
                    k_parts.len() >= components.len()
                        && head_comps.iter().all(|h| k_parts.contains(h))
                        && k_parts.iter().any(|kp| kp.starts_with(last_comp))
                } else {
                    false
                };
                if ordered_match || unordered_prefix_match {
                    for (ch, w) in list {
                        if !seen.contains(ch) {
                            prefix_hits.push((ch.clone(), *w));
                        }
                    }
                }
            }
            prefix_hits.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.cmp(&b.0)));
            for (ch, w) in prefix_hits {
                if seen.insert(ch.clone()) {
                    out.push((ch, w));
                    if out.len() >= 15 {
                        break;
                    }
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

    /// 清空并从文本重新加载自定义快捷短语（支持 `简码=位置,短语`、`简码=短语` 与 `简码\t短语[\t位置]`）
    pub fn clear_custom_phrases(&mut self) {
        self.custom_phrases.clear();
    }

    pub fn load_custom_phrases_file<P: AsRef<Path>>(&mut self, path: P) -> std::io::Result<usize> {
        let content = fs::read_to_string(path)?;
        Ok(self.load_custom_phrases_str(&content))
    }

    pub fn load_custom_phrases_str(&mut self, content: &str) -> usize {
        let mut count = 0;
        for raw_line in content.lines() {
            let line = raw_line.trim();
            if line.is_empty() || line.starts_with('#') || line.starts_with(';') {
                continue;
            }
            let Some((abbr, text, pos)) = parse_custom_phrase_line(line) else {
                continue;
            };
            let bucket = self.custom_phrases.entry(abbr).or_default();
            if let Some(existing) = bucket.iter_mut().find(|p| p.text == text) {
                existing.position = existing.position.min(pos);
            } else {
                bucket.push(CustomPhrase {
                    text,
                    position: pos,
                });
            }
            bucket.sort_by_key(|p| p.position);
            count += 1;
        }
        count
    }

    /// 精确查询自定义快捷短语
    pub fn lookup_custom_phrases(&self, abbr: &str) -> &[CustomPhrase] {
        self.custom_phrases
            .get(abbr)
            .map(Vec::as_slice)
            .unwrap_or(&[])
    }

    /// 按引用遍历声母简拼桶并过滤匹配项（避免混拼查询时无谓克隆整个桶）
    pub fn lookup_initials_matching<F>(&self, initials: &str, mut predicate: F) -> Vec<DictEntry>
    where
        F: FnMut(&DictEntry) -> bool,
    {
        let mut out = Vec::new();
        let mut seen = HashSet::new();
        if let Some(u) = self.user_initial.get(initials) {
            for entry in u {
                if predicate(entry) && seen.insert(entry.word.as_str()) {
                    out.push(entry.clone());
                }
            }
        }
        if let Some(b) = self.initial_map.get(initials) {
            for entry in b {
                if predicate(entry) && seen.insert(entry.word.as_str()) {
                    out.push(entry.clone());
                }
            }
        }
        out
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
                if bucket.len() > 120 {
                    bucket.truncate(120);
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

fn bigram_hash(prev: &str, next: &str) -> u64 {
    let mut h: u64 = 0xcbf29ce484222325;
    for &b in prev.as_bytes() {
        h ^= b as u64;
        h = h.wrapping_mul(0x100000001b3);
    }
    h ^= 0xff;
    h = h.wrapping_mul(0x100000001b3);
    for &b in next.as_bytes() {
        h ^= b as u64;
        h = h.wrapping_mul(0x100000001b3);
    }
    h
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

fn parse_custom_phrase_line(line: &str) -> Option<(String, String, usize)> {
    let (raw_abbr, raw_body, explicit_pos) = if let Some((abbr, rest)) = line.split_once('\t') {
        let mut parts = rest.splitn(2, '\t');
        let body = parts.next()?.trim_end();
        let pos = parts.next().and_then(|s| s.trim().parse::<usize>().ok());
        (abbr, body, pos)
    } else if let Some((abbr, rest)) = line.split_once('=') {
        if let Some((pos_str, body)) = rest.split_once(',') {
            if let Ok(pos) = pos_str.trim().parse::<usize>() {
                (abbr, body, Some(pos))
            } else {
                (abbr, rest, None)
            }
        } else {
            (abbr, rest, None)
        }
    } else {
        return None;
    };

    let abbr: String = raw_abbr
        .trim()
        .to_ascii_lowercase()
        .chars()
        .filter(|c| c.is_ascii_alphanumeric())
        .collect();
    if abbr.is_empty() || raw_body.is_empty() {
        return None;
    }

    let text = raw_body.replace("\\n", "\n").replace("\\t", "\t");
    let pos = explicit_pos.unwrap_or(2).max(1);
    Some((abbr, text, pos))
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

    #[test]
    fn loads_and_looks_up_custom_phrases() {
        let mut dict = Dictionary::default();
        let n = dict.load_custom_phrases_str(
            "# comment\n\
             yx=1,carl@example.com\n\
             dz=北京市朝阳区\\n测试路1号\n\
             hi=Hello, world\n\
             tel\t13800138000\t3\n",
        );
        assert_eq!(n, 4);
        assert_eq!(dict.lookup_custom_phrases("yx")[0].text, "carl@example.com");
        assert_eq!(dict.lookup_custom_phrases("yx")[0].position, 1);
        assert_eq!(dict.lookup_custom_phrases("dz")[0].text, "北京市朝阳区\n测试路1号");
        assert_eq!(dict.lookup_custom_phrases("dz")[0].position, 2);
        assert_eq!(dict.lookup_custom_phrases("hi")[0].text, "Hello, world");
        assert_eq!(dict.lookup_custom_phrases("tel")[0].position, 3);
    }

    #[test]
    fn save_user_dict_merges_concurrent_instances() {
        let dir = std::env::temp_dir().join(format!("xxpy-user-merge-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let path = dir.join("user.tsv");

        let mut d1 = Dictionary::default();
        d1.boost_word("小熊", "xiao xiong", 1);
        d1.save_user_dict_file(&path).unwrap();

        let mut d2 = Dictionary::default();
        d2.boost_word("拼音", "pin yin", 1);
        d2.save_user_dict_file(&path).unwrap();

        let mut d3 = Dictionary::default();
        let loaded = d3.load_user_dict_file(&path).unwrap();
        assert_eq!(loaded, 2);
        assert!(d3.lookup_exact("xiao xiong").iter().any(|e| e.word == "小熊"));
        assert!(d3.lookup_exact("pin yin").iter().any(|e| e.word == "拼音"));

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn skips_ascii_polluted_user_dict_and_next_word() {
        let mut d = Dictionary::default();
        d.boost_word("我ii", "wo", 1);
        d.record_next_word("我", "-奔驰", "ben chi");
        assert!(d.lookup_exact("wo").is_empty());
        assert!(d.lookup_associations("我", 5).is_empty());
    }
}
