//! 输入法引擎：音节路径展开 + Viterbi 整句组词 + 会话状态机

use std::collections::HashSet;
use std::path::PathBuf;

use crate::dict::{AssocEntry, DictEntry, Dictionary};
use crate::pinyin::{
    build_dag_with_boundaries, matching_syllables, syllable_initial_char, SegmentKind, SyllableEdge,
};

/// 输入按键事件（跨平台统一抽象）
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum KeyEvent {
    /// 可打印 ASCII 字符（'a'..='z'，'\'' 分词符，'1'..='9' 选词等）
    Char(char),
    /// 退格键
    Backspace,
    /// 空格键（默认上屏当前高亮候选词）
    Space,
    /// 回车键（默认上屏原始英文输入）
    Enter,
    /// Esc 键（清空当前输入态）
    Escape,
    /// 上一页候选词
    PageUp,
    /// 下一页候选词
    PageDown,
    /// 候选词高亮左/上移
    SelectPrev,
    /// 候选词高亮右/下移
    SelectNext,
    /// 选择并上屏第 idx 个联想词（0-based，仅在当前无拼音输入缓冲时生效）
    SelectAssociation(usize),
    /// 切换中/英文模式
    ToggleEnglish,
}

/// 单个候选词项
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Candidate {
    /// 候选词展示文本
    pub text: String,
    /// 对应的归一化拼音（可用于选词自学习）
    pub pinyin: String,
    /// 提示/补全标注（如在简拼或未打完音节时提示全拼）
    pub annotation: String,
}

/// 引擎处理完按键后的状态快照
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct InputState {
    /// 是否处于中文输入模式
    pub chinese_mode: bool,
    /// 原始按键缓冲（如 "woxiangdazi"）
    pub raw_input: String,
    /// 带分词分隔符的展示预编辑串（如 "wo'xiang'da'zi"）
    pub preedit: String,
    /// 当前页候选词列表
    pub candidates: Vec<Candidate>,
    /// 上屏后的下一词联想列表（当 raw_input 为空时提供）
    pub associations: Vec<Candidate>,
    /// 当前页内高亮候选索引
    pub highlighted_index: usize,
    /// 当前页码（从 0 开始）
    pub page: usize,
    /// 总页数
    pub total_pages: usize,
    /// 候选词总数
    pub total_candidates: usize,
    /// 本次按键触发的上屏文本（无上屏时为 None）
    pub committed_text: Option<String>,
    /// 引擎是否消费了本次按键（若为 false，宿主应用按常规键盘处理）
    pub handled: bool,
}

/// 引擎配置
#[derive(Debug, Clone)]
pub struct EngineConfig {
    pub page_size: usize,
    pub max_candidates: usize,
}

impl Default for EngineConfig {
    fn default() -> Self {
        Self {
            page_size: 5,
            max_candidates: 120,
        }
    }
}

/// 小熊拼音核心输入法引擎
pub struct PinyinEngine {
    dict: Dictionary,
    config: EngineConfig,
    chinese_mode: bool,
    raw_input: String,
    preedit: String,
    all_candidates: Vec<Candidate>,
    /// 与 `all_candidates` 一一对应的消费字母长度（用于逐字定音选词，如输入 xiaoxuan 先选"晓"保留 xuan）
    candidate_spans: Vec<usize>,
    /// 逐字选词过程中已锁定但尚未最终上屏的前缀片段
    locked_segments: Vec<(String, String)>,
    page: usize,
    highlighted_in_page: usize,
    /// 最近连续上屏的字词（用于自动学习相邻字词组合，例如先打"晓"再打"璇"自动记忆"晓璇"）
    recent_commits: Vec<(String, String)>,
    /// 刚刚上屏的字词（用于下一词上下文联想与后续按键协同重排）
    last_committed_word: Option<String>,
    /// 当前生效的下一词联想候选
    active_associations: Vec<AssocEntry>,
    /// 中文双引号开关状态（true 表示下一个输出 `“`，false 输出 `”`）
    double_quote_open: bool,
    /// 中文单引号开关状态（true 表示下一个输出 `‘`，false 输出 `’`）
    single_quote_open: bool,
    /// 用户历史词库持久化路径
    user_dict_path: Option<PathBuf>,
}

impl PinyinEngine {
    /// 使用内置默认词库创建引擎实例（自动加载 `dicts/full.tsv` 与用户历史词库）
    pub fn new() -> Self {
        let mut dict = Dictionary::with_starter_dict();
        for candidate_path in ["dicts/full.tsv", "core/dicts/full.tsv"] {
            if std::path::Path::new(candidate_path).exists() {
                let _ = dict.load_tsv_file(candidate_path);
                break;
            }
        }
        let mut engine = Self::with_dictionary(dict, EngineConfig::default());
        if let Some(user_path) = detect_default_user_dict_path() {
            engine.set_user_dict_path(user_path);
        }
        engine
    }

    /// 使用自定义词典与配置创建引擎实例（不读写磁盘，适合测试）
    pub fn with_dictionary(dict: Dictionary, config: EngineConfig) -> Self {
        Self {
            dict,
            config,
            chinese_mode: true,
            raw_input: String::new(),
            preedit: String::new(),
            all_candidates: Vec::new(),
            candidate_spans: Vec::new(),
            locked_segments: Vec::new(),
            page: 0,
            highlighted_in_page: 0,
            recent_commits: Vec::new(),
            last_committed_word: None,
            active_associations: Vec::new(),
            double_quote_open: true,
            single_quote_open: true,
            user_dict_path: None,
        }
    }

    /// 设置并加载用户历史词库文件路径
    pub fn set_user_dict_path(&mut self, path: PathBuf) {
        if path.exists() {
            let _ = self.dict.load_user_dict_file(&path);
        }
        self.user_dict_path = Some(path);
    }

    /// 调整每页候选词数量（例如移动端可设为 30 配合横向滚动候选条）
    pub fn set_page_size(&mut self, page_size: usize) {
        self.config.page_size = page_size.clamp(1, self.config.max_candidates);
        self.page = 0;
        self.highlighted_in_page = 0;
    }

    /// 按当前页内索引（0-based）直接选词（支持任意页大小，不受数字键 1..9 限制）
    pub fn select_candidate_in_page(&mut self, index: usize) -> InputState {
        if self.raw_input.is_empty() {
            return self.build_state(None, false);
        }
        let committed = self.commit_page_index(index);
        self.build_state(committed, true)
    }

    pub fn dictionary_mut(&mut self) -> &mut Dictionary {
        &mut self.dict
    }

    pub fn dictionary(&self) -> &Dictionary {
        &self.dict
    }

    /// 重置当前未上屏缓冲
    pub fn reset(&mut self) {
        self.raw_input.clear();
        self.preedit.clear();
        self.all_candidates.clear();
        self.candidate_spans.clear();
        self.locked_segments.clear();
        self.page = 0;
        self.highlighted_in_page = 0;
    }

    /// 重置未上屏缓冲并清空连续组词与联想上下文
    pub fn clear_context(&mut self) {
        self.reset();
        self.recent_commits.clear();
        self.last_committed_word = None;
        self.active_associations.clear();
    }

    /// 获取当前只读状态快照（无上屏事件）
    pub fn state(&self) -> InputState {
        self.build_state(None, false)
    }

    /// 处理按键事件并更新状态
    pub fn process_key(&mut self, event: KeyEvent) -> InputState {
        match event {
            KeyEvent::ToggleEnglish => {
                let committed = if !self.raw_input.is_empty() || !self.locked_segments.is_empty() {
                    let prefix: String = self.locked_segments.iter().map(|(w, _)| w.as_str()).collect();
                    let combined = format!("{prefix}{}", self.raw_input);
                    self.clear_context();
                    Some(combined)
                } else {
                    self.recent_commits.clear();
                    self.last_committed_word = None;
                    self.active_associations.clear();
                    None
                };
                self.chinese_mode = !self.chinese_mode;
                return self.build_state(committed, true);
            }
            KeyEvent::Escape => {
                if self.raw_input.is_empty() && self.locked_segments.is_empty() {
                    self.recent_commits.clear();
                    self.last_committed_word = None;
                    self.active_associations.clear();
                    return self.build_state(None, false);
                }
                self.clear_context();
                return self.build_state(None, true);
            }
            KeyEvent::Backspace => {
                if self.raw_input.is_empty() && self.locked_segments.is_empty() {
                    // 仅弹出最后一次上屏记录（例如输错一个字回删重打时保留前面的字继续组词）
                    self.recent_commits.pop();
                    if let Some((prev_word, _)) = self.recent_commits.last() {
                        self.last_committed_word = Some(prev_word.clone());
                        self.active_associations = self.dict.lookup_associations(prev_word, 6);
                    } else {
                        self.last_committed_word = None;
                        self.active_associations.clear();
                    }
                    return self.build_state(None, false);
                }
                self.raw_input.pop();
                if self.raw_input.is_empty() {
                    if let Some((_, prev_py)) = self.locked_segments.pop() {
                        self.raw_input = prev_py.replace(' ', "");
                    }
                }
                self.recompute();
                return self.build_state(None, true);
            }
            KeyEvent::Enter => {
                if self.raw_input.is_empty() && self.locked_segments.is_empty() {
                    self.recent_commits.clear();
                    self.last_committed_word = None;
                    self.active_associations.clear();
                    return self.build_state(None, false);
                }
                let prefix: String = self.locked_segments.iter().map(|(w, _)| w.as_str()).collect();
                let combined = format!("{prefix}{}", self.raw_input);
                self.clear_context();
                return self.build_state(Some(combined), true);
            }
            KeyEvent::Space => {
                if self.raw_input.is_empty() {
                    self.clear_context();
                    return self.build_state(None, false);
                }
                let committed = self.commit_page_index(self.highlighted_in_page);
                return self.build_state(committed, true);
            }
            KeyEvent::PageUp => {
                if self.raw_input.is_empty() {
                    return self.build_state(None, false);
                }
                if self.page > 0 {
                    self.page -= 1;
                    self.highlighted_in_page = 0;
                }
                return self.build_state(None, true);
            }
            KeyEvent::PageDown => {
                if self.raw_input.is_empty() {
                    return self.build_state(None, false);
                }
                let total_pages = self.total_pages();
                if self.page + 1 < total_pages {
                    self.page += 1;
                    self.highlighted_in_page = 0;
                }
                return self.build_state(None, true);
            }
            KeyEvent::SelectPrev => {
                if self.raw_input.is_empty() {
                    return self.build_state(None, false);
                }
                if self.highlighted_in_page > 0 {
                    self.highlighted_in_page -= 1;
                } else if self.page > 0 {
                    self.page -= 1;
                    self.highlighted_in_page = self.current_page_len().saturating_sub(1);
                }
                return self.build_state(None, true);
            }
            KeyEvent::SelectNext => {
                if self.raw_input.is_empty() {
                    return self.build_state(None, false);
                }
                let cur_len = self.current_page_len();
                if self.highlighted_in_page + 1 < cur_len {
                    self.highlighted_in_page += 1;
                } else if self.page + 1 < self.total_pages() {
                    self.page += 1;
                    self.highlighted_in_page = 0;
                }
                return self.build_state(None, true);
            }
            KeyEvent::SelectAssociation(idx) => {
                if !self.raw_input.is_empty() {
                    return self.build_state(None, false);
                }
                let Some(assoc) = self.active_associations.get(idx).cloned() else {
                    return self.build_state(None, false);
                };
                self.record_committed_candidate(&assoc.word, &assoc.pinyin);
                return self.build_state(Some(assoc.word), true);
            }
            KeyEvent::Char(ch) => return self.handle_char(ch),
        }
    }

    fn handle_char(&mut self, ch: char) -> InputState {
        if !self.chinese_mode {
            return self.build_state(None, false);
        }

        let lower = ch.to_ascii_lowercase();
        if lower.is_ascii_lowercase() {
            if self.raw_input.len() < 64 {
                self.raw_input.push(lower);
                self.recompute();
            }
            return self.build_state(None, true);
        }

        // 手动音节分隔符（'）
        if ch == '\'' && !self.raw_input.is_empty() {
            if !self.raw_input.ends_with('\'') {
                self.raw_input.push('\'');
                self.recompute();
            }
            return self.build_state(None, true);
        }

        // 数字选词 (1..=9)
        if !self.raw_input.is_empty() {
            if let Some(digit) = ch.to_digit(10) {
                if digit >= 1 && (digit as usize) <= self.config.page_size {
                    let committed = self.commit_page_index((digit as usize) - 1);
                    return self.build_state(committed, true);
                }
            }
            // 常见翻页快捷键 '-' / '='
            if ch == '-' {
                return self.process_key(KeyEvent::PageUp);
            }
            if ch == '=' {
                return self.process_key(KeyEvent::PageDown);
            }
            // 输入中文标点时，先把当前首选上屏并附带对应中文标点（不含 `'`，因其在输入态作音节分隔符）
            if let Some(cn_punc) = self.map_cn_punctuation_str(ch) {
                let committed = self.commit_page_index(self.highlighted_in_page);
                self.recent_commits.clear();
                self.last_committed_word = None;
                self.active_associations.clear();
                let mut combined = committed.unwrap_or_default();
                combined.push_str(&cn_punc);
                return self.build_state(Some(combined), true);
            }
        }

        // 中文标点直接映射（当缓冲为空时）
        if self.raw_input.is_empty() {
            if let Some(cn_punc) = self.map_cn_punctuation_str(ch) {
                self.recent_commits.clear();
                self.last_committed_word = None;
                self.active_associations.clear();
                return self.build_state(Some(cn_punc), true);
            }
        }

        self.build_state(None, false)
    }

    fn map_cn_punctuation_str(&mut self, ch: char) -> Option<String> {
        match ch {
            '"' => {
                let s = if self.double_quote_open { "“" } else { "”" };
                self.double_quote_open = !self.double_quote_open;
                Some(s.to_string())
            }
            '\'' => {
                let s = if self.single_quote_open { "‘" } else { "’" };
                self.single_quote_open = !self.single_quote_open;
                Some(s.to_string())
            }
            _ => try_map_cn_punctuation(ch).map(str::to_string),
        }
    }

    fn commit_page_index(&mut self, page_idx: usize) -> Option<String> {
        let abs_idx = self.page * self.config.page_size + page_idx;
        let cand = self.all_candidates.get(abs_idx).cloned();
        let span_len = self.candidate_spans.get(abs_idx).copied().unwrap_or(0);
        let remaining_letters = self.raw_input.chars().filter(|&c| c != '\'').count();

        match cand {
            Some(c) => {
                // 若只选中了前半段音节（例如输入 xiaoxuan 选了"晓"），锁定前缀并保留剩余拼音 "xuan" 继续选字
                if span_len > 0 && span_len < remaining_letters && !c.pinyin.is_empty() {
                    self.locked_segments.push((c.text, c.pinyin));
                    self.strip_consumed_letters(span_len);
                    self.recompute();
                    return None;
                }

                let (final_text, final_pinyin) = if self.locked_segments.is_empty() {
                    (c.text, c.pinyin)
                } else {
                    let mut text: String = self.locked_segments.iter().map(|(w, _)| w.as_str()).collect();
                    text.push_str(&c.text);
                    let mut pinyins: Vec<String> = self
                        .locked_segments
                        .iter()
                        .map(|(_, p)| p.clone())
                        .collect();
                    if !c.pinyin.is_empty() {
                        pinyins.push(c.pinyin);
                    }
                    (text, pinyins.join(" "))
                };

                if !final_pinyin.is_empty() {
                    self.record_committed_candidate(&final_text, &final_pinyin);
                } else {
                    self.clear_context();
                }
                self.reset();
                Some(final_text)
            }
            None => {
                let prefix: String = self.locked_segments.iter().map(|(w, _)| w.as_str()).collect();
                let combined = format!("{prefix}{}", self.raw_input);
                self.clear_context();
                if combined.is_empty() { None } else { Some(combined) }
            }
        }
    }

    fn strip_consumed_letters(&mut self, count: usize) {
        let mut consumed = 0usize;
        let mut cut_byte = 0usize;
        for (idx, ch) in self.raw_input.char_indices() {
            if consumed >= count {
                if ch == '\'' {
                    cut_byte = idx + ch.len_utf8();
                    continue;
                }
                break;
            }
            if ch != '\'' {
                consumed += 1;
            }
            cut_byte = idx + ch.len_utf8();
        }
        self.raw_input = self.raw_input[cut_byte..].to_string();
    }

    fn record_committed_candidate(&mut self, word: &str, pinyin: &str) {
        self.dict.boost_word(word, pinyin, 1);

        // 记录上下文二元联想（刚上屏 last_committed_word 后紧接着上屏 word）
        if let Some(ref prev_word) = self.last_committed_word {
            self.dict.record_next_word(prev_word, word, pinyin);
        }

        // 记录最近上屏片段并自动合并相邻单字/短词为新词（例如先打"晓"再打"璇" -> 记忆"晓璇"）
        self.recent_commits.push((word.to_string(), pinyin.to_string()));
        if self.recent_commits.len() > 4 {
            self.recent_commits.remove(0);
        }
        let len = self.recent_commits.len();
        if len >= 2 {
            for start_idx in (0..len - 1).rev() {
                let slice = &self.recent_commits[start_idx..len];
                let combined_text: String = slice.iter().map(|(w, _)| w.as_str()).collect();
                let char_count = combined_text.chars().count();
                if char_count <= 4 {
                    let combined_pinyin: String = slice
                        .iter()
                        .map(|(_, p)| p.as_str())
                        .collect::<Vec<_>>()
                        .join(" ");
                    self.dict.boost_word(&combined_text, &combined_pinyin, 1);
                } else {
                    break;
                }
            }
        }

        self.last_committed_word = Some(word.to_string());
        self.active_associations = self.dict.lookup_associations(word, 6);

        if let Some(ref path) = self.user_dict_path {
            let _ = self.dict.save_user_dict_file(path);
        }
    }

    /// 重新切分音节并生成整句与词组候选列表
    fn recompute(&mut self) {
        self.page = 0;
        self.highlighted_in_page = 0;
        self.all_candidates.clear();
        self.candidate_spans.clear();

        if self.raw_input.is_empty() {
            self.preedit.clear();
            return;
        }

        let (best_preedit, candidates, spans) = self.compose_candidates(&self.raw_input);
        let locked_prefix: String = self.locked_segments.iter().map(|(w, _)| w.as_str()).collect();
        self.preedit = if locked_prefix.is_empty() {
            best_preedit
        } else {
            format!("{locked_prefix}'{best_preedit}")
        };
        self.all_candidates = candidates;
        self.candidate_spans = spans;
    }

    fn compose_candidates(&self, raw: &str) -> (String, Vec<Candidate>, Vec<usize>) {
        // 提取纯字母序列并记录 `'` 强制分词边界，使得 `xi'an` 等既禁止跨越音节，又能跨 `'` 组成多字词（如 "西安"）
        let mut letters = String::with_capacity(raw.len());
        let mut forced_boundaries: Vec<bool> = Vec::with_capacity(raw.len());
        let mut pending_boundary = false;

        for ch in raw.chars() {
            if ch == '\'' {
                if !letters.is_empty() {
                    pending_boundary = true;
                }
            } else {
                letters.push(ch);
                forced_boundaries.push(pending_boundary);
                pending_boundary = false;
            }
        }

        if letters.is_empty() {
            return (raw.to_string(), Vec::new(), Vec::new());
        }

        let total_letters = letters.len();
        let sol = self.solve_letters(&letters, &forced_boundaries);
        let preedit = if raw.ends_with('\'') && !sol.best_syllables.is_empty() {
            format!("{}'", sol.best_syllables.join("'"))
        } else {
            sol.best_syllables.join("'")
        };

        let mut results: Vec<Candidate> = Vec::new();
        let mut spans: Vec<usize> = Vec::new();
        let mut seen: HashSet<String> = HashSet::new();

        // 上下文协同联想：如果刚上屏了前词（如"不好"），在接着打 y / ys / yisi 时把匹配的预测词（如"意思"）提权
        let context_matches = self.matching_context_predictions(&letters);
        if letters.len() >= 2 {
            for cand in &context_matches {
                if seen.insert(cand.text.clone()) {
                    results.push(cand.clone());
                    spans.push(total_letters);
                }
            }
        }

        // 1. 整句 Viterbi 最优拼接作为首候选
        if !sol.best_text.is_empty() && seen.insert(sol.best_text.clone()) {
            results.push(Candidate {
                text: sol.best_text.clone(),
                pinyin: sol.best_pinyin.clone(),
                annotation: String::new(),
            });
            spans.push(total_letters);
        }

        // 单字母输入时把上下文联想词紧随首字之后展示（不覆盖常见单字如"天/他"）
        if letters.len() == 1 {
            for cand in &context_matches {
                if seen.insert(cand.text.clone()) {
                    results.push(cand.clone());
                    spans.push(total_letters);
                }
            }
        }

        // 打字中长词补全联想（类似搜狗：打 "xiaoxiong" 除出"小熊"外，补充高频长词"小熊拼音/小熊在线"）
        let mut completion_cands: Vec<Candidate> = Vec::new();
        if letters.len() >= 4 && !sol.best_text.is_empty() && sol.best_text.chars().count() >= 2 {
            for ext in self.dict.lookup_associations(&sol.best_text, 4) {
                if ext.freq >= 5_000 {
                    let full_word = format!("{}{}", sol.best_text, ext.word);
                    let full_pinyin = if sol.best_pinyin.is_empty() {
                        ext.pinyin.clone()
                    } else {
                        format!("{} {}", sol.best_pinyin, ext.pinyin)
                    };
                    completion_cands.push(Candidate {
                        text: full_word,
                        pinyin: full_pinyin,
                        annotation: "联想".to_string(),
                    });
                    if completion_cands.len() >= 2 {
                        break;
                    }
                }
            }
        }

        // 2. 补充词典直查候选（包含多字词、单字及简拼候选），并在前几项后插入长词补全联想
        let mut extra_inserted = 0usize;
        for (cand, span_end) in sol.extra_candidates {
            if results.len() >= self.config.max_candidates {
                break;
            }
            if seen.insert(cand.text.clone()) {
                results.push(cand);
                spans.push(span_end);
                extra_inserted += 1;
                if extra_inserted == 2 && !completion_cands.is_empty() {
                    for comp in completion_cands.drain(..) {
                        if results.len() < self.config.max_candidates && seen.insert(comp.text.clone()) {
                            results.push(comp);
                            spans.push(total_letters);
                        }
                    }
                }
            }
        }
        for comp in completion_cands {
            if results.len() < self.config.max_candidates && seen.insert(comp.text.clone()) {
                results.push(comp);
                spans.push(total_letters);
            }
        }

        // 3. 兜底加入原始英文输入
        if seen.insert(raw.to_string()) {
            results.push(Candidate {
                text: raw.to_string(),
                pinyin: String::new(),
                annotation: "英文".to_string(),
            });
            spans.push(total_letters);
        }

        (preedit, results, spans)
    }

    /// 对剥离 `'` 后的字母序列运行带边界约束的 Viterbi 动态规划组词
    fn solve_letters(&self, chunk: &str, forced_boundaries: &[bool]) -> ChunkSolution {
        let n = chunk.len();
        let dag = build_dag_with_boundaries(chunk, forced_boundaries, true);

        #[derive(Clone)]
        struct DpNode {
            score: i64,
            prev: usize,
            text: String,
            pinyin: String,
            syllables: Vec<String>,
        }

        let mut dp: Vec<Option<DpNode>> = vec![None; n + 1];
        dp[0] = Some(DpNode {
            score: 0,
            prev: 0,
            text: String::new(),
            pinyin: String::new(),
            syllables: Vec::new(),
        });

        let mut scored_extra: Vec<(bool, bool, usize, usize, u32, Candidate)> = Vec::new();

        for start in 0..n {
            let Some(base_score) = dp[start].as_ref().map(|d| d.score) else {
                continue;
            };

            // 收集从 start 出发、最多 4 个音节的连续词组路径，并查词库打分
            let paths = collect_syllable_paths(&dag, start, 4);
            let mut matched_any_from_start = false;

            for path in paths {
                let end = path.end;
                let syl_strs: Vec<String> = path.edges.iter().map(|e| e.text.to_string()).collect();

                // 根据路径边类型查找词典候选
                let entries = self.lookup_path_entries(&path.edges);
                if entries.is_empty() {
                    continue;
                }
                matched_any_from_start = true;

                // 计算音节切分奖励/惩罚：单音节越完整紧凑（len^2）得分越高，避免 "xian" 被误拆为 "xi'an"
                let exact_compactness: i64 = path
                    .edges
                    .iter()
                    .filter(|e| e.kind == SegmentKind::Exact)
                    .map(|e| {
                        let l = e.text.len() as i64;
                        l * l * 4_500
                    })
                    .sum();
                let syllable_penalty = (path.edges.len() as i64) * -20_000;
                let non_exact_penalty: i64 = path
                    .edges
                    .iter()
                    .map(|e| match e.kind {
                        SegmentKind::Exact => 0,
                        SegmentKind::Prefix => -25_000,
                        SegmentKind::Initial => -45_000,
                    })
                    .sum();

                // 如果是整块完全匹配或从起点出发的词条，全部放入候选补充列表
                if start == 0 {
                    let is_full_match = end == n;
                    let is_all_exact = path.edges.iter().all(|e| e.kind == SegmentKind::Exact);
                    let syl_count = path.edges.len();
                    let take_limit = if is_full_match { 80 } else { 8 };
                    for entry in entries.iter().take(take_limit) {
                        scored_extra.push((
                            is_full_match,
                            is_all_exact,
                            end,
                            syl_count,
                            entry.freq,
                            Candidate {
                                text: entry.word.clone(),
                                pinyin: entry.pinyin.clone(),
                                annotation: if is_full_match && !is_all_exact {
                                    entry.pinyin.clone()
                                } else {
                                    String::new()
                                },
                            },
                        ));
                    }
                }

                // 取最高分条目更新 DP（优先完整紧凑音节、多字词与高频词，词频采用对数尺度兼容千万级语料词频）
                let best_entry = &entries[0];
                let multi_char_bonus = ((best_entry.syllable_count as i64) - 1) * 40_000;
                let char_len_bonus = (end - start) as i64 * 8_000;
                let freq_score = ((best_entry.freq.max(1) as f64).ln() * 1_000.0) as i64;
                let edge_score = base_score
                    + exact_compactness
                    + syllable_penalty
                    + multi_char_bonus
                    + char_len_bonus
                    + non_exact_penalty
                    + freq_score;

                let should_update = dp[end]
                    .as_ref()
                    .map_or(true, |cur| edge_score > cur.score);
                if should_update {
                    dp[end] = Some(DpNode {
                        score: edge_score,
                        prev: start,
                        text: best_entry.word.clone(),
                        pinyin: best_entry.pinyin.clone(),
                        syllables: syl_strs,
                    });
                }
            }

            // 兜底单字符退避步：保证 DP 永不断链（例如输入无法查到词的拼音字母）
            if !matched_any_from_start || dp[start + 1].is_none() {
                let fallback_score = base_score - 100_000;
                if dp[start + 1]
                    .as_ref()
                    .map_or(true, |cur| fallback_score > cur.score)
                {
                    let ch = &chunk[start..start + 1];
                    dp[start + 1] = Some(DpNode {
                        score: fallback_score,
                        prev: start,
                        text: ch.to_string(),
                        pinyin: String::new(),
                        syllables: vec![ch.to_string()],
                    });
                }
            }
        }

        // 回溯最优整句路径
        let mut rev_texts: Vec<String> = Vec::new();
        let mut rev_pinyins: Vec<String> = Vec::new();
        let mut rev_syllables: Vec<Vec<String>> = Vec::new();

        let mut cursor = n;
        while cursor > 0 {
            if let Some(node) = &dp[cursor] {
                rev_texts.push(node.text.clone());
                if !node.pinyin.is_empty() {
                    rev_pinyins.push(node.pinyin.clone());
                }
                rev_syllables.push(node.syllables.clone());
                cursor = node.prev;
            } else {
                break;
            }
        }

        rev_texts.reverse();
        rev_pinyins.reverse();
        rev_syllables.reverse();

        let best_syllables: Vec<String> = rev_syllables.into_iter().flatten().collect();

        // 对补充候选排序：全串匹配 > 全音节精准匹配 > 覆盖跨度 > 更少音节数(防止 xiao 优先拆为 xi'ao) > 词长 > 词频
        scored_extra.sort_by(|a, b| {
            b.0.cmp(&a.0)
                .then_with(|| b.1.cmp(&a.1))
                .then_with(|| b.2.cmp(&a.2))
                .then_with(|| a.3.cmp(&b.3))
                .then_with(|| b.5.text.chars().count().cmp(&a.5.text.chars().count()))
                .then_with(|| b.4.cmp(&a.4))
        });
        let extra_candidates: Vec<(Candidate, usize)> =
            scored_extra.into_iter().map(|x| (x.5, x.2)).collect();

        ChunkSolution {
            best_text: rev_texts.concat(),
            best_pinyin: rev_pinyins.join(" "),
            best_syllables,
            extra_candidates,
        }
    }

    fn lookup_path_entries(&self, edges: &[SyllableEdge<'_>]) -> Vec<DictEntry> {
        if edges.is_empty() {
            return Vec::new();
        }

        // 情况 A：全部是完整音节 -> 精准字典查询
        if edges.iter().all(|e| e.kind == SegmentKind::Exact) {
            let key = edges
                .iter()
                .map(|e| e.text)
                .collect::<Vec<_>>()
                .join(" ");
            return self.dict.lookup_exact(&key);
        }

        // 情况 B：前面全是完整音节，最后一条是 Prefix（输入过程中未打完的尾音节）
        let last_idx = edges.len() - 1;
        if edges[..last_idx].iter().all(|e| e.kind == SegmentKind::Exact)
            && edges[last_idx].kind == SegmentKind::Prefix
        {
            let prefix = edges[last_idx].text;
            let prefix_head: String = edges[..last_idx]
                .iter()
                .map(|e| e.text)
                .collect::<Vec<_>>()
                .join(" ");
            let mut merged: Vec<DictEntry> = Vec::new();
            for syl in matching_syllables(prefix) {
                let full_key = if prefix_head.is_empty() {
                    syl.to_string()
                } else {
                    format!("{prefix_head} {syl}")
                };
                merged.extend(self.dict.lookup_exact(&full_key));
            }
            merged.sort_by(|a, b| b.freq.cmp(&a.freq));
            let mut seen_words = HashSet::new();
            merged.retain(|e| seen_words.insert(e.word.clone()));
            return merged;
        }

        // 情况 C：2 个及以上字母构成的声母简拼（如 "zg", "xxy", "nh"）
        if edges.len() >= 2 && edges.iter().all(|e| e.text.len() == 1) {
            let initials: String = edges.iter().map(|e| e.text).collect();
            return self.dict.lookup_initials(&initials);
        }

        Vec::new()
    }

    fn current_page_len(&self) -> usize {
        let start = self.page * self.config.page_size;
        self.all_candidates
            .len()
            .saturating_sub(start)
            .min(self.config.page_size)
    }

    fn total_pages(&self) -> usize {
        if self.all_candidates.is_empty() {
            0
        } else {
            (self.all_candidates.len() + self.config.page_size - 1) / self.config.page_size
        }
    }

    fn build_state(&self, committed_text: Option<String>, handled: bool) -> InputState {
        let start = self.page * self.config.page_size;
        let end = (start + self.config.page_size).min(self.all_candidates.len());
        let page_candidates = if start < self.all_candidates.len() {
            self.all_candidates[start..end].to_vec()
        } else {
            Vec::new()
        };

        let associations = if self.raw_input.is_empty() {
            self.active_associations
                .iter()
                .take(self.config.page_size)
                .map(|a| Candidate {
                    text: a.word.clone(),
                    pinyin: a.pinyin.clone(),
                    annotation: "联想".to_string(),
                })
                .collect()
        } else {
            Vec::new()
        };

        InputState {
            chinese_mode: self.chinese_mode,
            raw_input: self.raw_input.clone(),
            preedit: self.preedit.clone(),
            candidates: page_candidates,
            associations,
            highlighted_index: self.highlighted_in_page,
            page: self.page,
            total_pages: self.total_pages(),
            total_candidates: self.all_candidates.len(),
            committed_text,
            handled,
        }
    }

    fn matching_context_predictions(&self, letters: &str) -> Vec<Candidate> {
        if letters.is_empty() || self.active_associations.is_empty() {
            return Vec::new();
        }
        let mut out = Vec::new();
        for assoc in &self.active_associations {
            let full_no_space: String = assoc.pinyin.chars().filter(|&c| c != ' ').collect();
            let full_u_no_space: String = assoc
                .pinyin
                .split(' ')
                .map(|syl| match syl {
                    "nve" => "nue",
                    "lve" => "lue",
                    _ => syl,
                })
                .collect();
            let initials: String = assoc
                .pinyin
                .split(' ')
                .filter_map(syllable_initial_char)
                .collect();

            let matched = full_no_space.starts_with(letters)
                || full_u_no_space.starts_with(letters)
                || (letters.len() >= 2 && initials.starts_with(letters));
            if matched {
                out.push(Candidate {
                    text: assoc.word.clone(),
                    pinyin: assoc.pinyin.clone(),
                    annotation: "联想".to_string(),
                });
                if out.len() >= 2 {
                    break;
                }
            }
        }
        out
    }
}

impl Default for PinyinEngine {
    fn default() -> Self {
        Self::new()
    }
}

struct ChunkSolution {
    best_text: String,
    best_pinyin: String,
    best_syllables: Vec<String>,
    extra_candidates: Vec<(Candidate, usize)>,
}

struct SyllablePath<'a> {
    edges: Vec<SyllableEdge<'a>>,
    end: usize,
}

fn collect_syllable_paths<'a>(
    dag: &[Vec<SyllableEdge<'a>>],
    start: usize,
    max_syllables: usize,
) -> Vec<SyllablePath<'a>> {
    let mut out = Vec::new();
    let mut current = Vec::new();
    dfs_paths(dag, start, max_syllables, &mut current, &mut out);
    out
}

fn dfs_paths<'a>(
    dag: &[Vec<SyllableEdge<'a>>],
    pos: usize,
    remaining: usize,
    current: &mut Vec<SyllableEdge<'a>>,
    out: &mut Vec<SyllablePath<'a>>,
) {
    if !current.is_empty() {
        out.push(SyllablePath {
            edges: current.clone(),
            end: pos,
        });
    }
    if remaining == 0 || pos >= dag.len() {
        return;
    }
    for edge in &dag[pos] {
        // 为控制分支爆炸，仅在全 Exact 或长度 <= 4 时继续延伸
        if edge.kind == SegmentKind::Prefix && remaining < 4 {
            // Prefix 只允许出现在路径末尾
            current.push(edge.clone());
            out.push(SyllablePath {
                edges: current.clone(),
                end: edge.end,
            });
            current.pop();
            continue;
        }
        current.push(edge.clone());
        dfs_paths(dag, edge.end, remaining - 1, current, out);
        current.pop();
    }
}

fn try_map_cn_punctuation(ch: char) -> Option<&'static str> {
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

fn detect_default_user_dict_path() -> Option<PathBuf> {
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


#[cfg(test)]
mod tests {
    use super::*;

    fn new_starter_engine() -> PinyinEngine {
        PinyinEngine::with_dictionary(Dictionary::with_starter_dict(), EngineConfig::default())
    }

    fn type_str(engine: &mut PinyinEngine, s: &str) -> InputState {
        let mut last = engine.state();
        for ch in s.chars() {
            last = engine.process_key(KeyEvent::Char(ch));
        }
        last
    }

    #[test]
    fn composes_brand_and_sentence() {
        let mut engine = new_starter_engine();
        let st = type_str(&mut engine, "xiaoxiongpinyin");
        assert_eq!(st.preedit, "xiao'xiong'pin'yin");
        assert_eq!(st.candidates[0].text, "小熊拼音");

        let commit = engine.process_key(KeyEvent::Space);
        assert_eq!(commit.committed_text.as_deref(), Some("小熊拼音"));
        assert!(commit.raw_input.is_empty());
    }

    #[test]
    fn resolves_changan_and_xian_ambiguity() {
        let mut engine = new_starter_engine();
        let st = type_str(&mut engine, "changan");
        assert_eq!(st.candidates[0].text, "长安");

        engine.reset();
        let st2 = type_str(&mut engine, "xi'an");
        assert_eq!(st2.preedit, "xi'an");
        assert_eq!(st2.candidates[0].text, "西安");

        engine.reset();
        let st3 = type_str(&mut engine, "xian");
        assert_eq!(st3.preedit, "xian");
        assert_ne!(st3.candidates[0].text, "西安");
    }

    #[test]
    fn supports_jianpin_and_number_selection() {
        let mut engine = new_starter_engine();
        let st = type_str(&mut engine, "zg");
        assert!(st.candidates.iter().any(|c| c.text == "中国"));

        engine.reset();
        let _ = type_str(&mut engine, "nihao");
        let sel = engine.process_key(KeyEvent::Char('1'));
        assert_eq!(sel.committed_text.as_deref(), Some("你好"));
    }

    #[test]
    fn supports_sentence_composition() {
        let mut engine = new_starter_engine();
        let st = type_str(&mut engine, "woxiangdazi");
        assert_eq!(st.preedit, "wo'xiang'da'zi");
        assert_eq!(st.candidates[0].text, "我想打字");
    }

    #[test]
    fn ranks_full_syllable_homophones_ahead_of_prefixes() {
        let mut engine = new_starter_engine();
        let st = type_str(&mut engine, "xiao");
        let page1_texts: Vec<&str> = st.candidates.iter().map(|c| c.text.as_str()).collect();
        assert!(page1_texts.contains(&"晓"));
        assert!(!page1_texts.contains(&"下"));
    }

    #[test]
    fn learns_consecutive_chars_and_recalls_by_abbreviation() {
        let mut engine = new_starter_engine();
        // 先打 "晓" (假设用户选了 "晓")
        let st1 = type_str(&mut engine, "xiao");
        let xiao_idx = st1
            .candidates
            .iter()
            .position(|c| c.text == "晓")
            .expect("starter dict should contain 晓");
        let c1 = engine.process_key(KeyEvent::Char(char::from_digit((xiao_idx + 1) as u32, 10).unwrap()));
        assert_eq!(c1.committed_text.as_deref(), Some("晓"));

        // 再打 "先" (或任意第二字，模拟连续单字上屏组成新词 "晓先")
        let _ = type_str(&mut engine, "xian");
        let c2 = engine.process_key(KeyEvent::Space);
        let second_char = c2.committed_text.expect("should commit second char");
        let combined = format!("晓{second_char}");

        // 打声母缩写 "xx" 应能直接排在最前打出组合词
        let abbr_state = type_str(&mut engine, "xx");
        assert_eq!(abbr_state.candidates[0].text, combined);

        // 打完整拼音 "xiaoxian" 也应优先出该词
        engine.reset();
        let full_state = type_str(&mut engine, "xiaoxian");
        assert_eq!(full_state.candidates[0].text, combined);
    }

    #[test]
    fn predicts_next_word_and_boosts_context_typing() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str("不好意思\tbu hao yi si\t160000\n不好\tbu hao\t120000\n意思\tyi si\t80000\n预算\tyu suan\t150000\n");
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        // 1. 上屏 "不好" 后应自动联想 "意思"
        let _ = type_str(&mut engine, "buhao");
        let committed = engine.process_key(KeyEvent::Space);
        assert_eq!(committed.committed_text.as_deref(), Some("不好"));
        assert_eq!(
            committed.associations.first().map(|c| c.text.as_str()),
            Some("意思")
        );

        // 2. 接着直接敲简拼 "ys" 时，上下文协同重排应把 "意思" 推到第 1 位（即便 "预算" 词频更高）
        let next_st = type_str(&mut engine, "ys");
        assert_eq!(next_st.candidates[0].text, "意思");

        // 3. 退格清空后再次验证点击联想词可直接上屏
        engine.clear_context();
        let _ = type_str(&mut engine, "buhao");
        let _ = engine.process_key(KeyEvent::Space);
        let assoc_commit = engine.process_key(KeyEvent::SelectAssociation(0));
        assert_eq!(assoc_commit.committed_text.as_deref(), Some("意思"));
    }

    #[test]
    fn completes_phrase_extensions_while_typing() {
        let mut engine = new_starter_engine();
        let st = type_str(&mut engine, "xiaoxiong");
        assert_eq!(st.candidates[0].text, "小熊");
        assert!(st.candidates.iter().any(|c| c.text == "小熊拼音" || c.text == "小熊输入法"));
    }

    #[test]
    fn maps_chinese_paired_punctuation() {
        let mut engine = new_starter_engine();
        let inputs = [
            ('(', "（"),
            (')', "）"),
            ('<', "《"),
            ('>', "》"),
            ('[', "【"),
            (']', "】"),
            ('"', "“"),
            ('"', "”"),
            ('\'', "‘"),
            ('\'', "’"),
            ('\\', "、"),
            ('^', "……"),
            ('_', "——"),
        ];
        for (ch, expected) in inputs {
            let st = engine.process_key(KeyEvent::Char(ch));
            assert_eq!(st.committed_text.as_deref(), Some(expected));
        }

        // 拼音缓冲非空时，逗号/右书名号自动先上屏首选词再追加中文标点
        let _ = type_str(&mut engine, "nihao");
        let st = engine.process_key(KeyEvent::Char('!'));
        assert_eq!(st.committed_text.as_deref(), Some("你好！"));
    }

    #[test]
    fn supports_partial_prefix_selection_and_learns_phrase() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str("小轩\txiao xuan\t50000\n晓\txiao\t66000\n璇\txuan\t40000\n选\txuan\t80000\n");
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        // 1. 输入 "xiaoxuan"
        let st1 = type_str(&mut engine, "xiaoxuan");
        assert_eq!(st1.candidates[0].text, "小轩");

        // 2. 翻页找到前缀单字 "晓" 并选中
        let mut found_xiao = None;
        for _ in 0..st1.total_pages {
            let cur = engine.state();
            if let Some(idx) = cur.candidates.iter().position(|c| c.text == "晓") {
                found_xiao = Some(idx);
                break;
            }
            engine.process_key(KeyEvent::PageDown);
        }
        let xiao_idx = found_xiao.expect("should find 晓 in xiaoxuan candidates");
        let mid = engine.process_key(KeyEvent::Char(char::from_digit((xiao_idx + 1) as u32, 10).unwrap()));
        // 选中前缀 "晓" 后不应提前上屏，而是锁定 "晓" 并保留剩余拼音 "xuan"
        assert_eq!(mid.committed_text, None);
        assert_eq!(mid.preedit, "晓'xuan");

        // 3. 在剩余拼音 "xuan" 中找到 "璇" 并选中
        let mut found_xuan = None;
        for _ in 0..mid.total_pages {
            let cur = engine.state();
            if let Some(idx) = cur.candidates.iter().position(|c| c.text == "璇") {
                found_xuan = Some(idx);
                break;
            }
            engine.process_key(KeyEvent::PageDown);
        }
        let xuan_idx = found_xuan.expect("should find 璇 in remaining xuan candidates");
        let done = engine.process_key(KeyEvent::Char(char::from_digit((xuan_idx + 1) as u32, 10).unwrap()));
        assert_eq!(done.committed_text.as_deref(), Some("晓璇"));

        // 4. 之后再打 "xiaoxuan" 或 "xx" 均应直接首出 "晓璇"
        let next_full = type_str(&mut engine, "xiaoxuan");
        assert_eq!(next_full.candidates[0].text, "晓璇");
        engine.reset();
        let next_abbr = type_str(&mut engine, "xx");
        assert_eq!(next_abbr.candidates[0].text, "晓璇");
    }

    #[test]
    fn backspace_on_empty_preserves_earlier_char_for_learning() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str("晓\txiao\t66000\n旋\txuan\t70000\n璇\txuan\t40000\n");
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        // 1. 先打 "晓"
        let st1 = type_str(&mut engine, "xiao");
        let xiao_idx = st1.candidates.iter().position(|c| c.text == "晓").unwrap();
        engine.process_key(KeyEvent::Char(char::from_digit((xiao_idx + 1) as u32, 10).unwrap()));

        // 2. 误选 "旋"
        let _ = type_str(&mut engine, "xuan");
        engine.process_key(KeyEvent::Space);

        // 3. 按退格删掉误选的 "旋"，重打 "璇"
        engine.process_key(KeyEvent::Backspace);
        let st3 = type_str(&mut engine, "xuan");
        let xuan_idx = st3.candidates.iter().position(|c| c.text == "璇").unwrap();
        engine.process_key(KeyEvent::Char(char::from_digit((xuan_idx + 1) as u32, 10).unwrap()));

        // 4. 依然应学习到 "晓璇"
        let next_full = type_str(&mut engine, "xiaoxuan");
        assert_eq!(next_full.candidates[0].text, "晓璇");
    }

    #[test]
    fn supports_custom_page_size_and_direct_selection() {
        let mut engine = new_starter_engine();
        engine.set_page_size(20);
        let st = type_str(&mut engine, "xiao");
        assert!(st.candidates.len() >= 6);
        let xiao_idx = st.candidates.iter().position(|c| c.text == "晓").unwrap();
        let committed = engine.select_candidate_in_page(xiao_idx);
        assert_eq!(committed.committed_text.as_deref(), Some("晓"));
    }

    #[test]
    fn supports_nue_and_lue_aliases_for_nve_and_lve() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str(
            "虐\tnve\t30741\n疟\tnve\t1012\n自虐\tzi nve\t15440\n\
             略\tlve\t301716\n策略\tce lve\t500386\n\
             怒\tnu\t50000\n饿\te\t40000\n自\tzi\t80000\n策\tce\t80000\n",
        );
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        let st_nue = type_str(&mut engine, "nue");
        assert_eq!(st_nue.preedit, "nue");
        assert_eq!(st_nue.candidates[0].text, "虐");
        assert!(st_nue.candidates.iter().any(|c| c.text == "疟"));

        engine.reset();
        let st_nve = type_str(&mut engine, "nve");
        assert_eq!(st_nve.preedit, "nve");
        assert_eq!(st_nve.candidates[0].text, "虐");

        engine.reset();
        let st_zinue = type_str(&mut engine, "zinue");
        assert_eq!(st_zinue.preedit, "zi'nue");
        assert_eq!(st_zinue.candidates[0].text, "自虐");

        engine.reset();
        let st_celue = type_str(&mut engine, "celue");
        assert_eq!(st_celue.preedit, "ce'lue");
        assert_eq!(st_celue.candidates[0].text, "策略");

        // 显式分隔符 nu'e 仍可切分为 nu + e
        engine.reset();
        let st_split = type_str(&mut engine, "nu'e");
        assert_eq!(st_split.preedit, "nu'e");
        assert_eq!(st_split.candidates[0].text, "怒饿");
    }
}
