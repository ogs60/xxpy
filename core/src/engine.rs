//! 输入法引擎：音节路径展开 + Viterbi 整句组词 + 会话状态机

use std::cmp::Reverse;
use std::collections::HashSet;
use std::path::PathBuf;
use std::time::SystemTime;

use crate::dict::{AssocEntry, DictEntry, Dictionary};
use crate::pinyin::{
    build_dag_with_boundaries, build_shuangpin_dag_with_boundaries, canonicalize_syllable,
    fuzzy_syllable_variants, matching_syllables, syllable_initial_char, FuzzyConfig, SegmentKind,
    ShuangpinScheme, SyllableEdge,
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
    /// 最大连续联想次数（达到上限后停止继续出联想词）
    pub max_associations: usize,
    pub fuzzy: FuzzyConfig,
    /// 双拼方案（Full 为全拼，或 Xiaohe / Ziranma / Microsoft / Sogou）
    pub shuangpin: ShuangpinScheme,
}

impl Default for EngineConfig {
    fn default() -> Self {
        Self {
            page_size: 5,
            max_candidates: 120,
            max_associations: 5,
            fuzzy: FuzzyConfig::default(),
            shuangpin: ShuangpinScheme::Full,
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
    /// 连续联想上屏次数（达到 `config.max_associations` 后停止继续联想）
    association_count: usize,
    /// 中文双引号开关状态（true 表示下一个输出 `“`，false 输出 `”`）
    double_quote_open: bool,
    /// 中文单引号开关状态（true 表示下一个输出 `‘`，false 输出 `’`）
    single_quote_open: bool,
    /// 上一次在空缓冲状态下直接输入的字符是否为阿拉伯数字（用于数字后智能半角 `.` / `:`）
    last_char_was_digit: bool,
    /// 用户历史词库持久化路径
    user_dict_path: Option<PathBuf>,
    /// 用户自定义快捷短语文件路径与上次加载修改时间（支持热更新）
    custom_phrases_path: Option<PathBuf>,
    custom_phrases_mtime: Option<SystemTime>,
}

impl PinyinEngine {
    /// 使用内置默认词库创建引擎实例（自动加载 `dicts/full.tsv` 与用户历史词库）
    pub fn new() -> Self {
        let mut engine = Self::new_empty();
        for candidate_path in ["dicts/full.tsv", "core/dicts/full.tsv"] {
            if std::path::Path::new(candidate_path).exists() {
                let _ = engine.dict.load_tsv_file(candidate_path);
                break;
            }
        }
        if let Some(user_path) = detect_default_user_dict_path() {
            engine.set_user_dict_path(user_path);
        }
        engine
    }

    /// 仅使用内置基础词库创建干净的引擎实例（不探测当前工作目录或环境变量，适合各端宿主显式加载词库）
    pub fn new_empty() -> Self {
        Self::with_dictionary(Dictionary::with_starter_dict(), EngineConfig::default())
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
            association_count: 0,
            double_quote_open: true,
            single_quote_open: true,
            last_char_was_digit: false,
            user_dict_path: None,
            custom_phrases_path: None,
            custom_phrases_mtime: None,
        }
    }

    /// 设置并加载用户历史词库文件路径（同目录下自动加载/初始化 `phrases.txt` 自定义短语）
    pub fn set_user_dict_path(&mut self, path: PathBuf) {
        if path.exists() {
            let _ = self.dict.load_user_dict_file(&path);
        }
        if let Some(dir) = path.parent() {
            let txt = dir.join("phrases.txt");
            let tsv = dir.join("phrases.tsv");
            let target = if txt.exists() {
                txt
            } else if tsv.exists() {
                tsv
            } else {
                if !cfg!(test) {
                    let _ = std::fs::create_dir_all(dir);
                    let template = "# 小熊拼音自定义快捷短语（支持热更新，保存后下一次输入立即生效）\n\
                                    # 格式：简码=位置,短语   或   简码=短语（默认排第 2 位）\n\
                                    # 示例（去掉行首 # 即可生效，\\n 可表示换行）：\n\
                                    # yx=1,carl@example.com\n\
                                    # dz=2,北京市朝阳区示例路 1 号\n\
                                    # sjh=1,13800138000\n";
                    let _ = std::fs::write(&txt, template);
                }
                txt
            };
            self.custom_phrases_path = Some(target);
            self.reload_custom_phrases_if_modified();
        }
        self.user_dict_path = Some(path);
    }

    fn reload_custom_phrases_if_modified(&mut self) {
        let Some(ref path) = self.custom_phrases_path else {
            return;
        };
        let Ok(meta) = std::fs::metadata(path) else {
            return;
        };
        let mtime = meta.modified().ok();
        if self.custom_phrases_mtime.is_some() && mtime == self.custom_phrases_mtime {
            return;
        }
        self.dict.clear_custom_phrases();
        if self.dict.load_custom_phrases_file(path).is_ok() {
            self.custom_phrases_mtime = mtime;
        }
    }

    /// 调整每页候选词数量（例如移动端可设为 30 配合横向滚动候选条）
    pub fn set_page_size(&mut self, page_size: usize) {
        self.config.page_size = page_size.clamp(1, self.config.max_candidates);
        self.page = 0;
        self.highlighted_in_page = 0;
    }

    /// 更新模糊音配置并在当前输入态生效
    pub fn set_fuzzy_config(&mut self, fuzzy: FuzzyConfig) {
        self.config.fuzzy = fuzzy;
        if !self.raw_input.is_empty() {
            self.recompute();
        }
    }

    /// 切换全拼/小熊双拼方案（0=全拼, 1=小熊双拼）
    pub fn set_shuangpin_scheme(&mut self, scheme: ShuangpinScheme) {
        self.config.shuangpin = scheme;
        if !self.raw_input.is_empty() {
            self.recompute();
        }
    }

    pub fn shuangpin_scheme(&self) -> ShuangpinScheme {
        self.config.shuangpin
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
        self.clear_association_context();
    }

    fn clear_association_context(&mut self) {
        self.recent_commits.clear();
        self.last_committed_word = None;
        self.active_associations.clear();
        self.association_count = 0;
        self.last_char_was_digit = false;
    }

    fn refresh_active_associations(&mut self, word: &str) {
        if self.association_count < self.config.max_associations {
            self.active_associations = self.dict.lookup_associations(word, 6);
        } else {
            self.active_associations.clear();
        }
    }

    /// 获取当前只读状态快照（无上屏事件）
    pub fn state(&self) -> InputState {
        self.build_state(None, false)
    }

    /// 只读预判当前状态下是否会消费该按键（与 `process_key` 的 `handled` 结果保持严格一致）
    pub fn will_consume_key(&self, event: &KeyEvent) -> bool {
        match *event {
            KeyEvent::ToggleEnglish => true,
            KeyEvent::Escape | KeyEvent::Backspace | KeyEvent::Enter => {
                !self.raw_input.is_empty() || !self.locked_segments.is_empty()
            }
            KeyEvent::Space
            | KeyEvent::PageUp
            | KeyEvent::PageDown
            | KeyEvent::SelectPrev
            | KeyEvent::SelectNext => !self.raw_input.is_empty(),
            KeyEvent::SelectAssociation(idx) => {
                self.raw_input.is_empty() && idx < self.active_associations.len()
            }
            KeyEvent::Char(ch) => self.will_consume_char(ch),
        }
    }

    fn will_consume_char(&self, ch: char) -> bool {
        if !self.chinese_mode {
            return false;
        }
        if self.raw_input.is_empty() && self.locked_segments.is_empty() {
            if ch.is_ascii_digit() {
                return false;
            }
            if self.last_char_was_digit && (ch == '.' || ch == ':') {
                return true;
            }
        }
        if !self.raw_input.is_empty() && self.is_url_or_email_mode() && is_url_or_email_body_char(ch)
        {
            return true;
        }
        if !self.raw_input.is_empty()
            && self.locked_segments.is_empty()
            && !self.is_v_special_mode()
            && should_enter_url_or_email(&self.raw_input, ch)
        {
            return true;
        }
        if !self.raw_input.is_empty() && self.is_v_expr_mode() {
            if is_v_expr_char(ch) || ch == '=' {
                return true;
            }
        }
        if ch.to_ascii_lowercase().is_ascii_lowercase() {
            return true;
        }
        if self.is_v_root_menu() && matches!(ch, '0' | '(' | '\'') {
            return true;
        }
        if self.is_v_symbol_menu()
            && (matches!(ch, '0' | '.' | '+' | '*' | '/' | '(' | ')' | '^' | '%')
                || ch
                    .to_digit(10)
                    .is_some_and(|d| (d as usize) > self.config.page_size))
        {
            return true;
        }
        if ch == ';'
            && self.config.shuangpin.uses_semicolon()
            && !self.raw_input.is_empty()
            && !self.is_v_special_mode()
            && !self.is_url_or_email_mode()
        {
            return true;
        }
        if ch == '\'' && !self.raw_input.is_empty() {
            return true;
        }
        if !self.raw_input.is_empty() {
            if let Some(digit) = ch.to_digit(10) {
                if (digit >= 1 && (digit as usize) <= self.config.page_size)
                    || (self.is_v_root_menu() && (1..=9).contains(&digit))
                {
                    return true;
                }
            }
            if ch == '-' || ch == '=' {
                return true;
            }
            return try_map_cn_punctuation(ch).is_some() || ch == '"';
        }
        try_map_cn_punctuation(ch).is_some() || matches!(ch, '"' | '\'')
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
                    self.clear_association_context();
                    None
                };
                self.chinese_mode = !self.chinese_mode;
                return self.build_state(committed, true);
            }
            KeyEvent::Escape => {
                if self.raw_input.is_empty() && self.locked_segments.is_empty() {
                    self.clear_association_context();
                    return self.build_state(None, false);
                }
                self.clear_context();
                return self.build_state(None, true);
            }
            KeyEvent::Backspace => {
                if self.raw_input.is_empty() && self.locked_segments.is_empty() {
                    // 仅弹出最后一次上屏记录（例如输错一个字回删重打时保留前面的字继续组词）
                    self.recent_commits.pop();
                    self.association_count = self.association_count.saturating_sub(1);
                    if let Some(prev_word) = self.recent_commits.last().map(|(w, _)| w.clone()) {
                        self.last_committed_word = Some(prev_word.clone());
                        self.refresh_active_associations(&prev_word);
                    } else {
                        self.last_committed_word = None;
                        self.association_count = 0;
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
                    self.clear_association_context();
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
                self.association_count = self.association_count.saturating_add(1);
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

        // 空缓冲状态下记录直接输入的数字，并为紧随其后的 '.' / ':' 提供智能半角输出
        if self.raw_input.is_empty() && self.locked_segments.is_empty() {
            if ch.is_ascii_digit() {
                self.last_char_was_digit = true;
                return self.build_state(None, false);
            }
            if self.last_char_was_digit && (ch == '.' || ch == ':') {
                self.last_char_was_digit = false;
                self.clear_association_context();
                return self.build_state(Some(ch.to_string()), true);
            }
            self.last_char_was_digit = false;
        }

        // 已处于网址/邮箱模式时，继续接收 ASCII 网址字符（保留大小写）
        if !self.raw_input.is_empty() && self.is_url_or_email_mode() && is_url_or_email_body_char(ch)
        {
            if self.raw_input.len() < 64 {
                self.raw_input.push(ch);
                self.recompute();
            }
            return self.build_state(None, true);
        }

        // 检测并进入网址/邮箱模式（如 www. / http: / https: / carl@）
        if !self.raw_input.is_empty()
            && self.locked_segments.is_empty()
            && !self.is_v_special_mode()
            && should_enter_url_or_email(&self.raw_input, ch)
        {
            if self.raw_input.len() < 64 {
                self.raw_input.push(ch);
                self.recompute();
            }
            return self.build_state(None, true);
        }

        // V 算式/数字/日期模式：数字与运算符直接追加到表达式中（按空格上屏选中结果）
        if !self.raw_input.is_empty() && self.is_v_expr_mode() {
            if is_v_expr_char(ch) {
                if self.raw_input.len() < 64 {
                    self.raw_input.push(ch);
                    self.recompute();
                }
                return self.build_state(None, true);
            }
            if ch == '=' {
                return self.process_key(KeyEvent::PageDown);
            }
        }

        if lower.is_ascii_lowercase() {
            self.last_char_was_digit = false;
            if self.raw_input.len() < 64 {
                self.raw_input.push(lower);
                self.recompute();
            }
            return self.build_state(None, true);
        }

        // V 主菜单下输入 '0' / '(' / '\'' 进入 V 数字与算式模式
        if self.is_v_root_menu() && matches!(ch, '0' | '(' | '\'') {
            if self.raw_input.len() < 64 {
                self.raw_input.push(ch);
                self.recompute();
            }
            return self.build_state(None, true);
        }

        // V 子菜单（v1..v9）下输入小数点、运算符、'0' 或超过页码的数字（如 v2026、v1+2、v1.5）升级为 V 数字/算式模式
        if self.is_v_symbol_menu()
            && (matches!(ch, '0' | '.' | '+' | '*' | '/' | '(' | ')' | '^' | '%')
                || ch
                    .to_digit(10)
                    .is_some_and(|d| (d as usize) > self.config.page_size))
        {
            if self.raw_input.len() < 64 {
                self.raw_input.push(ch);
                self.recompute();
            }
            return self.build_state(None, true);
        }

        // 小熊双拼下 ';' 代表韵母 ing（仅在拼音缓冲非空且非特殊模式时参与双拼）
        if ch == ';'
            && self.config.shuangpin.uses_semicolon()
            && !self.raw_input.is_empty()
            && !self.is_v_special_mode()
            && !self.is_url_or_email_mode()
        {
            if self.raw_input.len() < 64 {
                self.raw_input.push(';');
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

        // 以词定字：输入词组后按 '[' 取首字、按 ']' 取末字
        if !self.raw_input.is_empty()
            && !self.is_v_special_mode()
            && !self.is_url_or_email_mode()
            && (ch == '[' || ch == ']')
        {
            if let Some(committed) = self.try_commit_word_to_char(ch == '[') {
                return self.build_state(Some(committed), true);
            }
        }

        // 数字选词 (1..=9)
        if !self.raw_input.is_empty() {
            if let Some(digit) = ch.to_digit(10) {
                if digit >= 1 && (digit as usize) <= self.config.page_size {
                    let committed = self.commit_page_index((digit as usize) - 1);
                    return self.build_state(committed, true);
                }
                if self.is_v_root_menu() && (1..=9).contains(&digit) {
                    self.raw_input = format!("v{digit}");
                    self.recompute();
                    return self.build_state(None, true);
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
                self.clear_association_context();
                let mut combined = committed.unwrap_or_default();
                combined.push_str(&cn_punc);
                return self.build_state(Some(combined), true);
            }
        }

        // 中文标点直接映射（当缓冲为空时）
        if self.raw_input.is_empty() {
            if let Some(cn_punc) = self.map_cn_punctuation_str(ch) {
                self.clear_association_context();
                return self.build_state(Some(cn_punc), true);
            }
        }

        self.build_state(None, false)
    }

    fn is_v_symbol_menu(&self) -> bool {
        self.config.shuangpin == ShuangpinScheme::Full
            && self.locked_segments.is_empty()
            && V_MENU_CATEGORIES.iter().any(|c| c.key == self.raw_input)
    }

    fn is_v_expr_mode(&self) -> bool {
        self.config.shuangpin == ShuangpinScheme::Full
            && self.locked_segments.is_empty()
            && is_v_expr_input(&self.raw_input)
    }

    fn is_v_special_mode(&self) -> bool {
        self.is_v_root_menu() || self.is_v_symbol_menu() || self.is_v_expr_mode()
    }

    fn is_url_or_email_mode(&self) -> bool {
        self.locked_segments.is_empty() && is_url_or_email_input(&self.raw_input)
    }

    fn try_commit_word_to_char(&mut self, pick_first: bool) -> Option<String> {
        let abs_idx = self.page * self.config.page_size + self.highlighted_in_page;
        let cand = self.all_candidates.get(abs_idx)?.clone();
        let chars: Vec<char> = cand.text.chars().collect();
        if chars.len() < 2 {
            return None;
        }
        let chosen = if pick_first {
            chars[0]
        } else {
            chars[chars.len() - 1]
        };
        let chosen_str = chosen.to_string();

        let syls: Vec<&str> = cand.pinyin.split(' ').filter(|s| !s.is_empty()).collect();
        let chosen_pinyin = if syls.len() == chars.len() {
            if pick_first {
                syls[0].to_string()
            } else {
                syls[syls.len() - 1].to_string()
            }
        } else {
            self.dict
                .lookup_char_pinyin(&chosen_str)
                .unwrap_or("")
                .to_string()
        };

        if !chosen_pinyin.is_empty() {
            self.association_count = 0;
            self.record_committed_candidate(&chosen_str, &chosen_pinyin);
        } else {
            self.clear_context();
        }
        self.reset();
        Some(chosen_str)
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

    fn is_v_root_menu(&self) -> bool {
        self.config.shuangpin == ShuangpinScheme::Full
            && self.locked_segments.is_empty()
            && self.raw_input == "v"
    }

    fn commit_page_index(&mut self, page_idx: usize) -> Option<String> {
        let abs_idx = self.page * self.config.page_size + page_idx;
        if self.is_v_root_menu() {
            if let Some(cat) = V_MENU_CATEGORIES.get(abs_idx) {
                self.raw_input = cat.key.to_string();
                self.recompute();
                return None;
            }
        }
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
                    self.association_count = 0;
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
        self.refresh_active_associations(word);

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
        if self.raw_input.len() == 1 {
            self.reload_custom_phrases_if_modified();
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
        if self.locked_segments.is_empty() {
            if is_url_or_email_input(raw) {
                return compose_url_or_email(raw);
            }
            if self.config.shuangpin == ShuangpinScheme::Full {
                if let Some(v_menu) = compose_v_mode(raw) {
                    return v_menu;
                }
                if is_v_expr_input(raw) {
                    return compose_v_expr(raw);
                }
            }
        }
        if self.config.shuangpin == ShuangpinScheme::Full && letters.starts_with('u') {
            return self.compose_u_mode(raw, &letters, &forced_boundaries);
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

        // 1. 整句 K-best Viterbi 最优拼接作为首候选
        if !sol.best_text.is_empty() && seen.insert(sol.best_text.clone()) {
            results.push(Candidate {
                text: sol.best_text.clone(),
                pinyin: sol.best_pinyin.clone(),
                annotation: String::new(),
            });
            spans.push(total_letters);
        }

        // 日期 / 时间 / 星期动态快捷输入（紧随首选中文词之后）
        for dt_cand in datetime_candidates(&letters) {
            if seen.insert(dt_cand.text.clone()) {
                results.push(dt_cand);
                spans.push(total_letters);
            }
        }

        // 备选整句组合（当输入构成多段句子且存在不同高质量切分/同音句时展示）
        for (alt_text, alt_pinyin) in sol.alt_sentences {
            if results.len() >= self.config.max_candidates {
                break;
            }
            if seen.insert(alt_text.clone()) {
                results.push(Candidate {
                    text: alt_text,
                    pinyin: alt_pinyin,
                    annotation: String::new(),
                });
                spans.push(total_letters);
            }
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

        // 2. 补充词典直查候选（包含多字词、单字、英文及混拼候选），并在前几项后插入长词补全联想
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

        // 4. 插入用户自定义快捷短语（支持指定候选位置，如 1=首位、2=第二位）
        if self.locked_segments.is_empty() {
            for phrase in self.dict.lookup_custom_phrases(&letters) {
                if seen.insert(phrase.text.clone()) {
                    let insert_idx = phrase.position.saturating_sub(1).min(results.len());
                    results.insert(
                        insert_idx,
                        Candidate {
                            text: phrase.text.clone(),
                            pinyin: String::new(),
                            annotation: "短语".to_string(),
                        },
                    );
                    spans.insert(insert_idx, total_letters);
                }
            }
        }

        (preedit, results, spans)
    }

    /// `u` 模式拆字与笔画输入（如 udaxiao / uxiaoda -> 尖(jian)、umumu -> 林(lin)、uhsh -> 土(tu)）
    fn compose_u_mode(
        &self,
        raw: &str,
        letters: &str,
        forced_boundaries: &[bool],
    ) -> (String, Vec<Candidate>, Vec<usize>) {
        let total_letters = letters.len();
        if total_letters == 1 {
            return (
                "u".to_string(),
                vec![Candidate {
                    text: "u".to_string(),
                    pinyin: String::new(),
                    annotation: "拆字(如udaxiao→尖)".to_string(),
                }],
                vec![1],
            );
        }

        let body = &letters[1..];
        let body_bounds = &forced_boundaries[1..];
        let all_strokes = body
            .bytes()
            .all(|b| matches!(b, b'h' | b's' | b'p' | b'n' | b'z'));

        let mut scored_hits: Vec<(bool, u32, String)> = Vec::new();
        let mut best_parts: Vec<String> = Vec::new();

        if all_strokes {
            let stroke_strs: Vec<String> = body.chars().map(|c| c.to_string()).collect();
            let stroke_refs: Vec<&str> = stroke_strs.iter().map(String::as_str).collect();
            for (ch, w) in self.dict.lookup_chaizi(&stroke_refs, true) {
                scored_hits.push((true, w, ch));
            }
            best_parts.push(body.to_string());
        }

        let dag = build_dag_with_boundaries(body, body_bounds, true);
        let segs = collect_u_segmentations(&dag, body.len());
        for (idx, (all_exact, parts)) in segs.iter().enumerate() {
            let refs: Vec<&str> = parts.iter().map(String::as_str).collect();
            let hits = self.dict.lookup_chaizi(&refs, idx == 0);
            if !hits.is_empty() && (best_parts.is_empty() || all_strokes) {
                best_parts = parts.clone();
            }
            for (ch, w) in hits {
                scored_hits.push((*all_exact, w, ch));
            }
        }

        if best_parts.is_empty() {
            if let Some((_, first_parts)) = segs.first() {
                best_parts = first_parts.clone();
            } else {
                best_parts.push(body.to_string());
            }
        }

        scored_hits.sort_by(|a, b| b.0.cmp(&a.0).then_with(|| b.1.cmp(&a.1)));

        let mut results: Vec<Candidate> = Vec::new();
        let mut spans: Vec<usize> = Vec::new();
        let mut seen: HashSet<String> = HashSet::new();

        for (_, _, ch) in scored_hits {
            if results.len() >= self.config.max_candidates {
                break;
            }
            if seen.insert(ch.clone()) {
                let real_py = self.dict.lookup_char_pinyin(&ch).unwrap_or("");
                results.push(Candidate {
                    text: ch,
                    pinyin: real_py.to_string(),
                    annotation: if real_py.is_empty() {
                        "拆字".to_string()
                    } else {
                        real_py.to_string()
                    },
                });
                spans.push(total_letters);
            }
        }

        // 兼容 u 开头的英文词（如 update / user / ubuntu / usb）
        for en in self.dict.lookup_english(letters).iter().take(3) {
            if seen.insert(en.word.clone()) {
                results.push(Candidate {
                    text: en.word.clone(),
                    pinyin: String::new(),
                    annotation: "英文".to_string(),
                });
                spans.push(total_letters);
            }
        }

        if seen.insert(raw.to_string()) {
            results.push(Candidate {
                text: raw.to_string(),
                pinyin: String::new(),
                annotation: "英文".to_string(),
            });
            spans.push(total_letters);
        }

        let preedit = if raw.ends_with('\'') {
            format!("u'{}'", best_parts.join("'"))
        } else {
            format!("u'{}", best_parts.join("'"))
        };
        (preedit, results, spans)
    }

    /// 对剥离 `'` 后的字母序列运行带上下文 Bigram 评分的 K-Best Beam Viterbi 组词
    fn solve_letters(&self, chunk: &str, forced_boundaries: &[bool]) -> ChunkSolution {
        const BEAM_WIDTH: usize = 4;
        let n = chunk.len();
        let dag = if self.config.shuangpin == ShuangpinScheme::Full {
            build_dag_with_boundaries(chunk, forced_boundaries, true)
        } else {
            build_shuangpin_dag_with_boundaries(chunk, forced_boundaries, self.config.shuangpin, true)
        };

        #[derive(Clone)]
        struct DpNode {
            score: i64,
            text: String,
            pinyin: String,
            syllables: Vec<String>,
            last_word: String,
            segment_count: usize,
        }

        fn push_beam(beam: &mut Vec<DpNode>, cand: DpNode) {
            if let Some(existing) = beam.iter_mut().find(|n| n.text == cand.text) {
                if cand.score > existing.score {
                    *existing = cand;
                    beam.sort_by(|a, b| b.score.cmp(&a.score));
                }
                return;
            }
            if beam.len() < BEAM_WIDTH {
                beam.push(cand);
                beam.sort_by(|a, b| b.score.cmp(&a.score));
            } else if cand.score > beam[BEAM_WIDTH - 1].score {
                beam[BEAM_WIDTH - 1] = cand;
                beam.sort_by(|a, b| b.score.cmp(&a.score));
            }
        }

        let mut dp: Vec<Vec<DpNode>> = vec![Vec::new(); n + 1];
        dp[0].push(DpNode {
            score: 0,
            text: String::new(),
            pinyin: String::new(),
            syllables: Vec::new(),
            last_word: self.last_committed_word.clone().unwrap_or_default(),
            segment_count: 0,
        });

        // (is_full_match, match_tier, end, Reverse(syl_count), word_chars, freq, Candidate)
        let mut scored_extra: Vec<(bool, u8, usize, Reverse<usize>, usize, u32, Candidate)> = Vec::new();

        for start in 0..n {
            if dp[start].is_empty() {
                continue;
            }
            let prev_states = dp[start].clone();

            // 收集从 start 出发的音节路径（全拼最长 7 音节，含简拼/纠错/前缀最长 4 音节）
            let paths = collect_syllable_paths(&dag, start, 7);
            let mut matched_any_from_start = false;

            for path in paths {
                let end = path.end;
                let syl_strs: Vec<String> = if self.config.shuangpin == ShuangpinScheme::Full {
                    path.edges.iter().map(|e| e.text.to_string()).collect()
                } else {
                    path.edges.iter().map(|e| e.resolved.to_string()).collect()
                };

                let entries = self.lookup_path_entries(&path.edges);
                if entries.is_empty() {
                    continue;
                }
                matched_any_from_start = true;

                // 计算音节切分紧凑度：单音节越完整紧凑（len^2）得分越高，避免 "xian" 被误拆为 "xi'an"
                let exact_compactness: i64 = path
                    .edges
                    .iter()
                    .filter(|e| matches!(e.kind, SegmentKind::Exact | SegmentKind::Typo))
                    .map(|e| {
                        let l = e.resolved.len() as i64;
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
                        SegmentKind::Typo => -42_000,
                    })
                    .sum();

                if start == 0 {
                    let is_full_match = end == n;
                    let syl_count = path.edges.len();
                    let take_limit = if is_full_match { 80 } else { 8 };
                    for (entry, fuzzy_pen, match_tier) in entries.iter().take(take_limit) {
                        let word_chars = entry.word.chars().count();
                        let (eff_tier, eff_freq) = if *fuzzy_pen < 0 && syl_count >= 2 {
                            (3u8, (entry.freq / 16).max(1))
                        } else {
                            (*match_tier, entry.freq)
                        };
                        scored_extra.push((
                            is_full_match,
                            eff_tier,
                            end,
                            Reverse(syl_count),
                            word_chars,
                            eff_freq,
                            Candidate {
                                text: entry.word.clone(),
                                pinyin: entry.pinyin.clone(),
                                annotation: if is_full_match && (*match_tier < 3 || *fuzzy_pen < 0) {
                                    entry.pinyin.clone()
                                } else {
                                    String::new()
                                },
                            },
                        ));
                    }
                }

                // 让排名前 3 的精准词与排名前 1 的模糊词进入 Beam，配合 Bigram 上下文打分竞争
                const WORD_PENALTY: i64 = -25_000;
                let mut exact_taken = 0usize;
                let mut fuzzy_taken = 0usize;
                for (entry, fuzzy_pen, _match_tier) in &entries {
                    if *fuzzy_pen < 0 {
                        if fuzzy_taken >= 1 {
                            continue;
                        }
                        fuzzy_taken += 1;
                    } else {
                        if exact_taken >= 3 {
                            continue;
                        }
                        exact_taken += 1;
                    }
                    let multi_char_bonus = ((entry.syllable_count as i64) - 1) * 40_000;
                    let char_len_bonus = (end - start) as i64 * 8_000;
                    let freq_score = ((entry.freq.max(1) as f64).ln() * 2_000.0) as i64;
                    let base_edge = WORD_PENALTY
                        + exact_compactness
                        + syllable_penalty
                        + multi_char_bonus
                        + char_len_bonus
                        + non_exact_penalty
                        + fuzzy_pen
                        + freq_score;

                    for prev in &prev_states {
                        let bigram = self.dict.bigram_score(&prev.last_word, &entry.word);
                        let mut next_text = prev.text.clone();
                        next_text.push_str(&entry.word);
                        let mut next_pinyin = prev.pinyin.clone();
                        if !entry.pinyin.is_empty() {
                            if !next_pinyin.is_empty() {
                                next_pinyin.push(' ');
                            }
                            next_pinyin.push_str(&entry.pinyin);
                        }
                        let mut next_syls = prev.syllables.clone();
                        next_syls.extend(syl_strs.iter().cloned());

                        push_beam(
                            &mut dp[end],
                            DpNode {
                                score: prev.score + base_edge + bigram,
                                text: next_text,
                                pinyin: next_pinyin,
                                syllables: next_syls,
                                last_word: entry.word.clone(),
                                segment_count: prev.segment_count + 1,
                            },
                        );
                    }
                }
            }

            // 英文词库混输边（支持纯英文词或句中夹杂英文，如 woyongpythonxiedaima）
            let max_en_end = (start + 16).min(n);
            for end in (start + 2)..=max_en_end {
                if (start + 1..end).any(|idx| forced_boundaries.get(idx).copied().unwrap_or(false)) {
                    break;
                }
                let slice = &chunk[start..end];
                let en_entries = self.dict.lookup_english(slice);
                if en_entries.is_empty() {
                    continue;
                }
                matched_any_from_start = true;
                if start == 0 {
                    let is_full_match = end == n;
                    let take_limit = if is_full_match { 3 } else { 1 };
                    for en in en_entries.iter().take(take_limit) {
                        scored_extra.push((
                            is_full_match,
                            2,
                            end,
                            Reverse(1),
                            en.word.chars().count(),
                            en.freq,
                            Candidate {
                                text: en.word.clone(),
                                pinyin: String::new(),
                                annotation: "英文".to_string(),
                            },
                        ));
                    }
                }

                let best_en = &en_entries[0];
                let en_score = -25_000 + (end - start) as i64 * 14_000 - 12_000
                    + ((best_en.freq.max(1) as f64).ln() * 1_500.0) as i64;
                for prev in &prev_states {
                    let mut next_text = prev.text.clone();
                    next_text.push_str(&best_en.word);
                    let mut next_syls = prev.syllables.clone();
                    next_syls.push(slice.to_string());
                    push_beam(
                        &mut dp[end],
                        DpNode {
                            score: prev.score + en_score,
                            text: next_text,
                            pinyin: prev.pinyin.clone(),
                            syllables: next_syls,
                            last_word: best_en.word.clone(),
                            segment_count: prev.segment_count + 1,
                        },
                    );
                }
            }

            // 兜底单字符退避步：保证 DP 永不断链（例如输入无法查到词的拼音字母）
            if !matched_any_from_start || dp[start + 1].is_empty() {
                let ch = &chunk[start..start + 1];
                for prev in &prev_states {
                    let mut next_text = prev.text.clone();
                    next_text.push_str(ch);
                    let mut next_syls = prev.syllables.clone();
                    next_syls.push(ch.to_string());
                    push_beam(
                        &mut dp[start + 1],
                        DpNode {
                            score: prev.score - 100_000,
                            text: next_text,
                            pinyin: prev.pinyin.clone(),
                            syllables: next_syls,
                            last_word: ch.to_string(),
                            segment_count: prev.segment_count + 1,
                        },
                    );
                }
            }
        }

        let (best_text, best_pinyin, best_syllables, alt_sentences) =
            if let Some(best) = dp[n].first() {
                let alts = if best.segment_count >= 2 {
                    dp[n]
                        .iter()
                        .skip(1)
                        .filter(|node| node.text != best.text)
                        .take(2)
                        .map(|node| (node.text.clone(), node.pinyin.clone()))
                        .collect()
                } else {
                    Vec::new()
                };
                (
                    best.text.clone(),
                    best.pinyin.clone(),
                    best.syllables.clone(),
                    alts,
                )
            } else {
                (String::new(), String::new(), Vec::new(), Vec::new())
            };

        // 对补充候选排序：全串匹配 > 精准层(Exact > 英文 > 模糊/混拼 > 纠错) > 覆盖跨度 > 更少音节数 > 词长 > 词频
        scored_extra.sort_by(|a, b| {
            b.0.cmp(&a.0)
                .then_with(|| b.1.cmp(&a.1))
                .then_with(|| b.2.cmp(&a.2))
                .then_with(|| b.3.cmp(&a.3))
                .then_with(|| b.4.cmp(&a.4))
                .then_with(|| b.5.cmp(&a.5))
        });
        let extra_candidates: Vec<(Candidate, usize)> =
            scored_extra.into_iter().map(|x| (x.6, x.2)).collect();

        ChunkSolution {
            best_text,
            best_pinyin,
            best_syllables,
            alt_sentences,
            extra_candidates,
        }
    }

    fn lookup_path_entries(&self, edges: &[SyllableEdge<'_>]) -> Vec<(DictEntry, i64, u8)> {
        if edges.is_empty() {
            return Vec::new();
        }

        let has_initial = edges.iter().any(|e| e.kind == SegmentKind::Initial);
        let has_prefix = edges.iter().any(|e| e.kind == SegmentKind::Prefix);
        let typo_count = edges.iter().filter(|e| e.kind == SegmentKind::Typo).count();

        // 情况 A：全部由完整音节或纠错音节构成 -> 精准查询 + 模糊音扩展
        if !has_initial && !has_prefix {
            let key = edges
                .iter()
                .map(|e| e.resolved)
                .collect::<Vec<_>>()
                .join(" ");
            let base_tier = if typo_count == 0 { 3u8 } else { 0u8 };
            let mut out: Vec<(DictEntry, i64, u8)> = self
                .dict
                .lookup_exact(&key)
                .into_iter()
                .map(|e| (e, 0, base_tier))
                .collect();

            // 仅对无手误且 <= 3 音节的路径补充模糊音检索，避免分支过大
            if typo_count == 0 && edges.len() <= 3 {
                let mut seen_words: HashSet<String> =
                    out.iter().map(|(e, _, _)| e.word.clone()).collect();
                let take_fuzzy = if edges.len() == 1 { 6 } else { 4 };

                for i in 0..edges.len() {
                    let variants = fuzzy_syllable_variants(edges[i].resolved, &self.config.fuzzy);
                    for v in variants {
                        let alt_key = edges
                            .iter()
                            .enumerate()
                            .map(|(j, e)| if j == i { v } else { e.resolved })
                            .collect::<Vec<_>>()
                            .join(" ");
                        for e in self.dict.lookup_exact(&alt_key).into_iter().take(take_fuzzy) {
                            if seen_words.insert(e.word.clone()) {
                                out.push((e, -12_000, 1));
                            }
                        }
                    }
                }

                // 2 音节若前一步和精准均未命中，尝试两字同时模糊替换（如 "zongceng" -> "zhong cheng"）
                if out.is_empty() && edges.len() == 2 {
                    let v0 = fuzzy_syllable_variants(edges[0].resolved, &self.config.fuzzy);
                    let v1 = fuzzy_syllable_variants(edges[1].resolved, &self.config.fuzzy);
                    for a in &v0 {
                        for b in &v1 {
                            let alt_key = format!("{a} {b}");
                            for e in self.dict.lookup_exact(&alt_key).into_iter().take(4) {
                                if seen_words.insert(e.word.clone()) {
                                    out.push((e, -24_000, 1));
                                }
                            }
                        }
                    }
                }
            }
            return out;
        }

        // 情况 B：前面全是完整音节，最后一条是 Prefix（或双拼单键 Initial 预览）
        let last_idx = edges.len() - 1;
        if edges[..last_idx].iter().all(|e| e.kind == SegmentKind::Exact)
            && (edges[last_idx].kind == SegmentKind::Prefix
                || (edges.len() == 1 && edges[last_idx].kind == SegmentKind::Initial))
        {
            let prefix = edges[last_idx].resolved;
            let prefix_head: String = edges[..last_idx]
                .iter()
                .map(|e| e.resolved)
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
            return merged.into_iter().map(|e| (e, 0, 1)).collect();
        }

        // 情况 C：通用简拼与混拼（如 "zg", "zhg", "xiaoxpy", "wxiang", "bjtianqi"）
        if edges.len() >= 2 && typo_count == 0 {
            let initials: String = edges
                .iter()
                .filter_map(|e| e.resolved.chars().next())
                .collect();
            if initials.len() == edges.len() {
                let mut matched = self.dict.lookup_initials_matching(&initials, |entry| {
                    entry_matches_edges(entry, edges, &self.config.fuzzy)
                });

                // 2 音节混拼（1 Exact + 1 Initial/Prefix，如 "wxiang"）若简拼桶命中较少，按首字母展开补充确保 100% 召回
                if edges.len() == 2 && matched.len() < 3 {
                    let mut seen_words: HashSet<String> =
                        matched.iter().map(|e| e.word.clone()).collect();
                    if edges[0].kind == SegmentKind::Exact
                        && matches!(edges[1].kind, SegmentKind::Initial | SegmentKind::Prefix)
                    {
                        let head = canonicalize_syllable(edges[0].resolved);
                        for syl in matching_syllables(edges[1].resolved) {
                            let full_key = format!("{head} {syl}");
                            for e in self.dict.lookup_exact(&full_key).into_iter().take(4) {
                                if seen_words.insert(e.word.clone()) {
                                    matched.push(e);
                                }
                            }
                        }
                        matched.sort_by(|a, b| b.freq.cmp(&a.freq));
                    } else if matches!(edges[0].kind, SegmentKind::Initial | SegmentKind::Prefix)
                        && edges[1].kind == SegmentKind::Exact
                    {
                        let tail = canonicalize_syllable(edges[1].resolved);
                        for syl in matching_syllables(edges[0].resolved) {
                            let full_key = format!("{syl} {tail}");
                            for e in self.dict.lookup_exact(&full_key).into_iter().take(4) {
                                if seen_words.insert(e.word.clone()) {
                                    matched.push(e);
                                }
                            }
                        }
                        matched.sort_by(|a, b| b.freq.cmp(&a.freq));
                    }
                }
                return matched.into_iter().map(|e| (e, 0, 1)).collect();
            }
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
    alt_sentences: Vec<(String, String)>,
    extra_candidates: Vec<(Candidate, usize)>,
}

struct SyllablePath<'a> {
    edges: Vec<SyllableEdge<'a>>,
    end: usize,
}

fn collect_u_segmentations(dag: &[Vec<SyllableEdge<'_>>], target_len: usize) -> Vec<(bool, Vec<String>)> {
    fn dfs(
        dag: &[Vec<SyllableEdge<'_>>],
        pos: usize,
        target_len: usize,
        all_exact: bool,
        cur: &mut Vec<String>,
        out: &mut Vec<(bool, Vec<String>)>,
    ) {
        if out.len() >= 24 {
            return;
        }
        if pos == target_len {
            if !cur.is_empty() {
                out.push((all_exact, cur.clone()));
            }
            return;
        }
        if cur.len() >= 6 || pos >= dag.len() {
            return;
        }
        for edge in &dag[pos] {
            match edge.kind {
                SegmentKind::Exact => {
                    cur.push(edge.resolved.to_string());
                    dfs(dag, edge.end, target_len, all_exact, cur, out);
                    cur.pop();
                }
                SegmentKind::Prefix if edge.end == target_len => {
                    cur.push(edge.resolved.to_string());
                    dfs(dag, edge.end, target_len, false, cur, out);
                    cur.pop();
                }
                _ => {}
            }
        }
    }

    let mut out = Vec::new();
    let mut cur = Vec::new();
    dfs(dag, 0, target_len, true, &mut cur, &mut out);
    // 优先全音节切分且音节数更少（紧凑，如 da'xiao 优于 da'xi'ao）
    out.sort_by(|a, b| b.0.cmp(&a.0).then_with(|| a.1.len().cmp(&b.1.len())));
    out
}

fn collect_syllable_paths<'a>(
    dag: &[Vec<SyllableEdge<'a>>],
    start: usize,
    max_syllables: usize,
) -> Vec<SyllablePath<'a>> {
    let mut out = Vec::new();
    let mut current = Vec::new();
    dfs_paths(dag, start, max_syllables, false, false, &mut current, &mut out);
    out
}

fn dfs_paths<'a>(
    dag: &[Vec<SyllableEdge<'a>>],
    pos: usize,
    remaining: usize,
    has_non_exact: bool,
    has_typo: bool,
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
    if has_non_exact && current.len() >= 4 {
        return;
    }
    for edge in &dag[pos] {
        if edge.kind == SegmentKind::Prefix {
            // Prefix 只允许出现在路径末尾，且最多 4 音节
            if current.len() < 4 && !has_typo {
                current.push(edge.clone());
                out.push(SyllablePath {
                    edges: current.clone(),
                    end: edge.end,
                });
                current.pop();
            }
            continue;
        }
        let next_non_exact = has_non_exact || edge.kind != SegmentKind::Exact;
        if next_non_exact && current.len() >= 4 {
            continue;
        }
        if edge.kind == SegmentKind::Typo && (has_typo || has_non_exact) {
            continue;
        }
        let next_typo = has_typo || edge.kind == SegmentKind::Typo;
        current.push(edge.clone());
        dfs_paths(
            dag,
            edge.end,
            remaining - 1,
            next_non_exact,
            next_typo,
            current,
            out,
        );
        current.pop();
    }
}

fn entry_matches_edges(entry: &DictEntry, edges: &[SyllableEdge<'_>], fuzzy: &FuzzyConfig) -> bool {
    if entry.syllable_count != edges.len() {
        return false;
    }
    let mut syl_iter = entry.pinyin.split(' ');
    for edge in edges {
        let Some(syl) = syl_iter.next() else {
            return false;
        };
        let matched = match edge.kind {
            SegmentKind::Exact | SegmentKind::Typo => {
                let canon = canonicalize_syllable(edge.resolved);
                syl == canon || fuzzy_syllable_variants(canon, fuzzy).contains(&syl)
            }
            SegmentKind::Initial | SegmentKind::Prefix => {
                syl.starts_with(edge.resolved)
                    || (fuzzy.n_l
                        && ((edge.resolved == "n" && syl.starts_with('l'))
                            || (edge.resolved == "l" && syl.starts_with('n'))))
                    || (fuzzy.zh_z && edge.resolved == "zh" && syl.starts_with('z'))
                    || (fuzzy.ch_c && edge.resolved == "ch" && syl.starts_with('c'))
                    || (fuzzy.sh_s && edge.resolved == "sh" && syl.starts_with('s'))
            }
        };
        if !matched {
            return false;
        }
    }
    syl_iter.next().is_none()
}

fn datetime_candidates(letters: &str) -> Vec<Candidate> {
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

struct VMenuCategory {
    key: &'static str,
    title: &'static str,
    items: &'static [&'static str],
}

const V_MENU_CATEGORIES: &[VMenuCategory] = &[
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
fn compose_v_mode(raw: &str) -> Option<(String, Vec<Candidate>, Vec<usize>)> {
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

fn is_v_expr_input(raw: &str) -> bool {
    if raw.len() < 2 || !raw.starts_with('v') {
        return false;
    }
    if V_MENU_CATEGORIES.iter().any(|c| c.key == raw) {
        return false;
    }
    !raw[1..].starts_with(|c: char| c.is_ascii_alphabetic())
}

fn is_v_expr_char(ch: char) -> bool {
    ch.is_ascii_digit() || matches!(ch, '+' | '-' | '*' | '/' | '(' | ')' | '.' | '^' | '%')
}

fn is_url_or_email_input(raw: &str) -> bool {
    let lower = raw.to_ascii_lowercase();
    raw.contains('@')
        || lower.contains("://")
        || lower.starts_with("www.")
        || lower.starts_with("http:")
        || lower.starts_with("https:")
        || lower.starts_with("ftp:")
        || lower.starts_with("localhost:")
}

fn should_enter_url_or_email(raw: &str, ch: char) -> bool {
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

fn is_url_or_email_body_char(ch: char) -> bool {
    ch.is_ascii_alphanumeric()
        || matches!(
            ch,
            '.' | ':' | '/' | '@' | '-' | '_' | '?' | '=' | '&' | '#' | '%' | '~' | '+'
        )
}

fn compose_url_or_email(raw: &str) -> (String, Vec<Candidate>, Vec<usize>) {
    let cands = vec![Candidate {
        text: raw.to_string(),
        pinyin: String::new(),
        annotation: "网址/邮箱".to_string(),
    }];
    let spans = vec![raw.chars().count()];
    (raw.to_string(), cands, spans)
}

/// `v` 数字大写、金额大写、日期转换与实时算式计算器
fn compose_v_expr(raw: &str) -> (String, Vec<Candidate>, Vec<usize>) {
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

    #[test]
    fn supports_mixed_full_and_initial_pinyin() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str(
            "北京天气\tbei jing tian qi\t80000\n\
             我想\two xiang\t150000\n",
        );
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        let st1 = type_str(&mut engine, "xiaoxpy");
        assert!(st1.candidates.iter().any(|c| c.text == "小熊拼音"));

        engine.reset();
        let st2 = type_str(&mut engine, "wxiang");
        assert!(st2.candidates.iter().any(|c| c.text == "我想"));

        engine.reset();
        let st3 = type_str(&mut engine, "zhg");
        assert!(st3.candidates.iter().any(|c| c.text == "中国"));

        engine.reset();
        let st4 = type_str(&mut engine, "bjtianqi");
        assert!(st4.candidates.iter().any(|c| c.text == "北京天气"));
    }

    #[test]
    fn supports_fuzzy_pinyin_without_hurting_exact() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str(
            "时间\tshi jian\t8000000\n\
             城市\tcheng shi\t3000000\n\
             明天\tming tian\t5000000\n\
             南方\tnan fang\t2000000\n\
             是\tshi\t15000000\n\
             四\tsi\t1500000\n\
             思\tsi\t800000\n",
        );
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        // 精准输入 si 时，精准字 "四" 仍排在模糊音 "是" 前面
        let st_si = type_str(&mut engine, "si");
        assert_eq!(st_si.candidates[0].text, "四");

        // 模糊音词汇自动命中
        engine.reset();
        assert_eq!(type_str(&mut engine, "sijian").candidates[0].text, "时间");

        engine.reset();
        assert_eq!(type_str(&mut engine, "zongguo").candidates[0].text, "中国");

        engine.reset();
        assert_eq!(type_str(&mut engine, "chengsi").candidates[0].text, "城市");

        engine.reset();
        assert_eq!(type_str(&mut engine, "mintian").candidates[0].text, "明天");

        // 开启 n/l 模糊音后 lanfang -> 南方
        let mut cfg = FuzzyConfig::default();
        cfg.n_l = true;
        engine.set_fuzzy_config(cfg);
        engine.reset();
        assert_eq!(type_str(&mut engine, "lanfang").candidates[0].text, "南方");
    }

    #[test]
    fn corrects_adjacent_transposition_typos() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str(
            "我们\two men\t9000000\n\
             北京\tbei jing\t8000000\n\
             今天\tjin tian\t7000000\n",
        );
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        assert_eq!(type_str(&mut engine, "womne").candidates[0].text, "我们");

        engine.reset();
        assert_eq!(type_str(&mut engine, "beijnig").candidates[0].text, "北京");

        engine.reset();
        assert_eq!(type_str(&mut engine, "jintina").candidates[0].text, "今天");

        engine.reset();
        assert!(type_str(&mut engine, "zhogn").candidates.iter().any(|c| c.text == "中"));
    }

    #[test]
    fn disambiguates_homophones_using_bigram_context() {
        let mut dict = Dictionary::with_starter_dict();
        // 故意让 "取" 的单字词频高于 "去"，且 "背景" 词频高于 "北京"，验证 Bigram 上下文胜出
        dict.load_tsv_str(
            "去\tqu\t100000\n\
             取\tqu\t200000\n\
             北京\tbei jing\t50000\n\
             背景\tbei jing\t60000\n",
        );
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        let st = type_str(&mut engine, "woqubeijing");
        assert_eq!(st.candidates[0].text, "我去北京");
        assert!(st.candidates.iter().any(|c| c.text == "我去背景"));
    }

    #[test]
    fn supports_mixed_english_words() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str(
            "用\tyong\t2000000\n\
             写\txie\t1500000\n\
             代码\tdai ma\t500000\n\
             爱\tai\t2000000\n",
        );
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        let st_py = type_str(&mut engine, "python");
        assert_eq!(st_py.candidates[0].text, "Python");

        engine.reset();
        let st_mix = type_str(&mut engine, "woyongpythonxiedaima");
        assert_eq!(st_mix.candidates[0].text, "我用Python写代码");

        // 与合法拼音冲突的英文词（如 "ai"），拼音首选仍保持在第一位，英文跟在候选内
        engine.reset();
        let st_ai = type_str(&mut engine, "ai");
        assert_eq!(st_ai.candidates[0].text, "爱");
        assert!(st_ai.candidates.iter().any(|c| c.text == "AI"));
    }

    #[test]
    fn provides_live_date_time_weekday() {
        let mut engine = new_starter_engine();

        let st_rq = type_str(&mut engine, "rq");
        assert!(st_rq.candidates.iter().any(|c| c.annotation == "日期" && c.text.contains('-')));

        engine.reset();
        let st_sj = type_str(&mut engine, "sj");
        assert!(st_sj.candidates.iter().any(|c| c.annotation == "时间" && c.text.contains(':')));

        engine.reset();
        let st_xq = type_str(&mut engine, "xq");
        assert!(st_xq.candidates.iter().any(|c| c.annotation == "星期" && c.text.starts_with("星期")));
    }

    #[test]
    fn supports_u_mode_chaizi_and_strokes() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str("尖\tjian\t300000\n鑫\txin\t100000\n林\tlin\t500000\n森\tsen\t400000\n土\ttu\t600000\n");
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        // 部件任意顺序均能出 "尖" 并标出读音 "jian"
        let st1 = type_str(&mut engine, "udaxiao");
        assert_eq!(st1.preedit, "u'da'xiao");
        assert_eq!(st1.candidates[0].text, "尖");
        assert_eq!(st1.candidates[0].annotation, "jian");

        engine.reset();
        let st2 = type_str(&mut engine, "uxiaoda");
        assert_eq!(st2.candidates[0].text, "尖");

        // 打字中前缀预览 (udax -> 尖)
        engine.reset();
        let st_mid = type_str(&mut engine, "udax");
        assert!(st_mid.candidates.iter().any(|c| c.text == "尖"));

        // 叠字拆字
        engine.reset();
        assert_eq!(type_str(&mut engine, "umumu").candidates[0].text, "林");
        engine.reset();
        assert_eq!(type_str(&mut engine, "umumumu").candidates[0].text, "森");
        engine.reset();
        assert_eq!(type_str(&mut engine, "ujinjinjin").candidates[0].text, "鑫");

        // 笔画拆字 (uhsh -> 土)
        engine.reset();
        assert_eq!(type_str(&mut engine, "uhsh").candidates[0].text, "土");

        // 兼容 u 开头的英文词
        engine.reset();
        assert_eq!(type_str(&mut engine, "update").candidates[0].text, "update");
    }

    #[test]
    fn limits_consecutive_associations_to_five() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str(
            "甲乙\tjia yi\t100000\n\
             乙丙\tyi bing\t100000\n\
             丙丁\tbing ding\t100000\n\
             丁戊\tding wu\t100000\n\
             戊己\twu ji\t100000\n\
             己庚\tji geng\t100000\n\
             庚辛\tgeng xin\t100000\n\
             甲\tjia\t200000\n",
        );
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());
        assert_eq!(engine.config.max_associations, 5);

        let _ = type_str(&mut engine, "jia");
        let st0 = engine.process_key(KeyEvent::Space);
        assert_eq!(st0.committed_text.as_deref(), Some("甲"));
        assert_eq!(st0.associations.first().map(|c| c.text.as_str()), Some("乙"));

        let expected = ["乙", "丙", "丁", "戊", "己"];
        for (step, word) in expected.iter().enumerate() {
            let st = engine.process_key(KeyEvent::SelectAssociation(0));
            assert!(st.handled);
            assert_eq!(st.committed_text.as_deref(), Some(*word));
            if step < 4 {
                assert!(
                    !st.associations.is_empty(),
                    "step {step} should still offer next association"
                );
            } else {
                assert!(
                    st.associations.is_empty(),
                    "5th association commit must stop further associations"
                );
            }
        }

        // 第 6 次继续选联想应无效果
        let extra = engine.process_key(KeyEvent::SelectAssociation(0));
        assert!(!extra.handled);
        assert_eq!(extra.committed_text, None);
        assert!(extra.associations.is_empty());

        // 退格删掉第 5 个联想词后应恢复到第 4 个词的联想（可再选 1 次）
        let back = engine.process_key(KeyEvent::Backspace);
        assert!(!back.handled);
        assert_eq!(back.associations.first().map(|c| c.text.as_str()), Some("己"));

        let st5_again = engine.process_key(KeyEvent::SelectAssociation(0));
        assert_eq!(st5_again.committed_text.as_deref(), Some("己"));
        assert!(st5_again.associations.is_empty());

        // 重新通过拼音正常上屏新词后，应重置联想次数上限
        let _ = type_str(&mut engine, "jia");
        let reset_st = engine.process_key(KeyEvent::Space);
        assert_eq!(reset_st.committed_text.as_deref(), Some("甲"));
        assert_eq!(reset_st.associations.first().map(|c| c.text.as_str()), Some("乙"));
    }

    #[test]
    fn supports_sogou_v_mode_menu_and_submenus() {
        let mut engine = new_starter_engine();

        // 1. 输入 v 弹出特殊菜单，前 4 项对应 v1..v4
        let v_root = engine.process_key(KeyEvent::Char('v'));
        assert_eq!(v_root.raw_input, "v");
        assert_eq!(v_root.preedit, "v");
        assert_eq!(v_root.candidates[0].text, "标点符号");
        assert_eq!(v_root.candidates[0].annotation, "v1");
        assert_eq!(v_root.candidates[1].text, "数字序号");
        assert_eq!(v_root.candidates[1].annotation, "v2");
        assert_eq!(v_root.candidates[2].text, "数学单位");
        assert_eq!(v_root.candidates[2].annotation, "v3");
        assert_eq!(v_root.candidates[3].text, "日文平假名");
        assert_eq!(v_root.candidates[3].annotation, "v4");

        // 2. 按 2 进入 v2（数字序号），不会把"数字序号"四字上屏
        let v2 = engine.process_key(KeyEvent::Char('2'));
        assert_eq!(v2.committed_text, None);
        assert_eq!(v2.raw_input, "v2");
        assert_eq!(v2.preedit, "v2");
        assert_eq!(v2.candidates[0].text, "①");

        // 3. 在 v2 内翻页并选词上屏
        let v2_p2 = engine.process_key(KeyEvent::Char('='));
        assert_eq!(v2_p2.page, 1);
        assert_eq!(v2_p2.candidates[0].text, "⑥");
        let committed_sym = engine.process_key(KeyEvent::Char('1'));
        assert_eq!(committed_sym.committed_text.as_deref(), Some("⑥"));
        assert!(committed_sym.raw_input.is_empty());

        // 4. 在 v4（日文平假名）按退格可回到 v 主菜单，在主菜单直接按 6 可进入 v6
        let _ = engine.process_key(KeyEvent::Char('v'));
        let v4 = engine.process_key(KeyEvent::Char('4'));
        assert_eq!(v4.candidates[0].text, "あ");
        let back_to_root = engine.process_key(KeyEvent::Backspace);
        assert_eq!(back_to_root.raw_input, "v");
        assert_eq!(back_to_root.candidates[0].text, "标点符号");

        let v6 = engine.process_key(KeyEvent::Char('6'));
        assert_eq!(v6.raw_input, "v6");
        assert_eq!(v6.candidates[0].text, "α");

        // 5. v 开头的英文词（如 vscode）不受影响
        engine.clear_context();
        let vs_st = type_str(&mut engine, "vscode");
        assert!(vs_st.candidates.iter().any(|c| c.text == "VSCode"));
    }

    #[test]
    fn supports_v_mode_calculator_numbers_and_date() {
        let mut engine = new_starter_engine();

        // 1. 算式计算：v(50+30)/4 -> 20
        let calc = type_str(&mut engine, "v(50+30)/4");
        assert_eq!(calc.candidates[0].text, "20");
        assert_eq!(calc.candidates[0].annotation, "计算结果");
        assert_eq!(calc.candidates[1].text, "(50+30)/4=20");
        let commit_calc = engine.process_key(KeyEvent::Space);
        assert_eq!(commit_calc.committed_text.as_deref(), Some("20"));

        // 2. 乘方与优先级：v1+2^3*2 -> 17
        let calc2 = type_str(&mut engine, "v1+2^3*2");
        assert_eq!(calc2.candidates[0].text, "17");
        engine.clear_context();

        // 3. 数字与人民币大写：v'34.56 / v0123
        let num = type_str(&mut engine, "v'34.56");
        assert_eq!(num.candidates[0].text, "三十四点五六");
        assert_eq!(num.candidates[1].text, "叁拾肆点伍陆");
        assert_eq!(num.candidates[2].text, "叁拾肆元伍角陆分");
        engine.clear_context();

        let num2 = type_str(&mut engine, "v0123");
        assert_eq!(num2.candidates[0].text, "一百二十三");
        assert_eq!(num2.candidates[1].text, "壹佰贰拾叁");
        assert_eq!(num2.candidates[2].text, "壹佰贰拾叁元整");
        engine.clear_context();

        // 4. 日期转换：v2026.12.12
        let date_st = type_str(&mut engine, "v2026.12.12");
        assert_eq!(date_st.candidates[0].text, "2026年12月12日");
        assert_eq!(date_st.candidates[1].text, "二〇二六年十二月十二日");
    }

    #[test]
    fn supports_word_to_char_brackets_and_custom_phrases() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str("尴尬\tgan ga\t150000\n你好\tni hao\t200000\n");
        dict.load_custom_phrases_str("yx=1,carl@example.com\ndz=2,北京市朝阳区\n");
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        // 1. 以词定字：[ 取首字、] 取末字，且未破坏空缓冲下的中文书括号 【】
        let _ = type_str(&mut engine, "ganga");
        let first = engine.process_key(KeyEvent::Char('['));
        assert_eq!(first.committed_text.as_deref(), Some("尴"));
        assert!(first.raw_input.is_empty());

        let _ = type_str(&mut engine, "ganga");
        let last = engine.process_key(KeyEvent::Char(']'));
        assert_eq!(last.committed_text.as_deref(), Some("尬"));

        let bracket = engine.process_key(KeyEvent::Char('['));
        assert_eq!(bracket.committed_text.as_deref(), Some("【"));

        // 2. 自定义短语（支持指定首位 / 第 2 位）
        let yx_st = type_str(&mut engine, "yx");
        assert_eq!(yx_st.candidates[0].text, "carl@example.com");
        assert_eq!(yx_st.candidates[0].annotation, "短语");
        engine.clear_context();

        let dz_st = type_str(&mut engine, "dz");
        assert_eq!(dz_st.candidates[1].text, "北京市朝阳区");
    }

    #[test]
    fn supports_url_email_mode_and_smart_digit_punctuation() {
        let mut engine = new_starter_engine();

        // 1. 数字后紧跟 '.' / ':' 输出半角，中文后仍输出全角 '。' / '：'
        let d = engine.process_key(KeyEvent::Char('3'));
        assert!(!d.handled);
        let dot = engine.process_key(KeyEvent::Char('.'));
        assert!(dot.handled);
        assert_eq!(dot.committed_text.as_deref(), Some("."));

        let d2 = engine.process_key(KeyEvent::Char('1'));
        assert!(!d2.handled);
        let colon = engine.process_key(KeyEvent::Char(':'));
        assert_eq!(colon.committed_text.as_deref(), Some(":"));

        let _ = type_str(&mut engine, "nihao");
        let cn_dot = engine.process_key(KeyEvent::Char('.'));
        assert_eq!(cn_dot.committed_text.as_deref(), Some("你好。"));

        // 2. 网址与邮箱自动识别保持半角标点
        let url_st = type_str(&mut engine, "www.GitHub.com");
        assert_eq!(url_st.candidates[0].text, "www.GitHub.com");
        let url_commit = engine.process_key(KeyEvent::Space);
        assert_eq!(url_commit.committed_text.as_deref(), Some("www.GitHub.com"));

        let email_st = type_str(&mut engine, "carl@Example.com");
        assert_eq!(email_st.candidates[0].text, "carl@Example.com");
        let email_commit = engine.process_key(KeyEvent::Space);
        assert_eq!(email_commit.committed_text.as_deref(), Some("carl@Example.com"));
    }

    #[test]
    fn supports_shuangpin_modes_without_u_or_v_conflicts() {
        let mut dict = Dictionary::with_starter_dict();
        dict.load_tsv_str(
            "小熊\txiao xiong\t200000\n\
             中国\tzhong guo\t250000\n\
             双拼\tshuang pin\t180000\n\
             什么\tshen me\t220000\n\
             冰\tbing\t100000\n\
             爱\tai\t200000\n",
        );
        let mut engine = PinyinEngine::with_dictionary(dict, EngineConfig::default());

        // 搜狗双拼：xcxs -> 小熊, vsgo -> 中国, udpn -> 双拼, ufme -> 什么, b; -> 冰, ol -> 爱
        engine.set_shuangpin_scheme(ShuangpinScheme::Sogou);
        let st_xx = type_str(&mut engine, "xcxs");
        assert_eq!(st_xx.preedit, "xiao'xiong");
        assert_eq!(st_xx.candidates[0].text, "小熊");
        engine.clear_context();

        // v 在双拼下作 zh 声母，不能误入 V 菜单
        let st_v = engine.process_key(KeyEvent::Char('v'));
        assert_ne!(st_v.candidates[0].annotation, "v1");
        let st_vsgo = type_str(&mut engine, "sgo");
        assert_eq!(st_vsgo.candidates[0].text, "中国");
        engine.clear_context();

        // u 在双拼下作 sh 声母，不能误入 u 拆字模式
        let st_udpn = type_str(&mut engine, "udpn");
        assert_eq!(st_udpn.candidates[0].text, "双拼");
        engine.clear_context();

        let st_ufme = type_str(&mut engine, "ufme");
        assert_eq!(st_ufme.candidates[0].text, "什么");
        engine.clear_context();

        // 空缓冲下 ';' 仍输出中文 '；'，拼音后 ';' 参与拼写 ing
        let semi_empty = engine.process_key(KeyEvent::Char(';'));
        assert_eq!(semi_empty.committed_text.as_deref(), Some("；"));

        let st_bing = type_str(&mut engine, "b;");
        assert_eq!(st_bing.candidates[0].text, "冰");
        engine.clear_context();

        let st_ai = type_str(&mut engine, "ol");
        assert_eq!(st_ai.candidates[0].text, "爱");
    }

    #[test]
    fn will_consume_key_matches_process_key_handled() {
        let scenarios: &[(&str, ShuangpinScheme, bool)] = &[
            ("", ShuangpinScheme::Full, true),
            ("", ShuangpinScheme::Full, false),
            ("nihao", ShuangpinScheme::Full, true),
            ("v", ShuangpinScheme::Full, true),
            ("v1", ShuangpinScheme::Full, true),
            ("v1+2", ShuangpinScheme::Full, true),
            ("www.", ShuangpinScheme::Full, true),
            ("b", ShuangpinScheme::Sogou, true),
        ];
        let events = [
            KeyEvent::ToggleEnglish,
            KeyEvent::Escape,
            KeyEvent::Backspace,
            KeyEvent::Enter,
            KeyEvent::Space,
            KeyEvent::PageUp,
            KeyEvent::PageDown,
            KeyEvent::SelectPrev,
            KeyEvent::SelectNext,
            KeyEvent::SelectAssociation(0),
            KeyEvent::Char('a'),
            KeyEvent::Char('Z'),
            KeyEvent::Char('0'),
            KeyEvent::Char('1'),
            KeyEvent::Char('5'),
            KeyEvent::Char('6'),
            KeyEvent::Char('.'),
            KeyEvent::Char(':'),
            KeyEvent::Char(','),
            KeyEvent::Char(';'),
            KeyEvent::Char('\''),
            KeyEvent::Char('"'),
            KeyEvent::Char('-'),
            KeyEvent::Char('='),
            KeyEvent::Char('['),
            KeyEvent::Char(']'),
            KeyEvent::Char('/'),
            KeyEvent::Char('@'),
            KeyEvent::Char('+'),
            KeyEvent::Char('('),
            KeyEvent::Char(' '),
        ];
        for &(seed, scheme, cn_mode) in scenarios {
            for ev in &events {
                let mut engine = new_starter_engine();
                engine.set_shuangpin_scheme(scheme);
                if !cn_mode {
                    engine.process_key(KeyEvent::ToggleEnglish);
                }
                if !seed.is_empty() {
                    type_str(&mut engine, seed);
                }
                let pred = engine.will_consume_key(ev);
                let actual = engine.process_key(ev.clone()).handled;
                assert_eq!(
                    pred, actual,
                    "mismatch for seed={seed:?} scheme={scheme:?} cn={cn_mode} ev={ev:?}"
                );
            }
        }
    }
}
