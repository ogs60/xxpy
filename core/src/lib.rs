//! 小熊拼音共享核心引擎 (`xiaoxiong_core`)

pub mod dict;
pub mod engine;
pub(crate) mod engine_helpers;
pub mod ffi;
pub mod pinyin;

pub use dict::{AssocEntry, DictEntry, Dictionary, EnglishEntry};
pub use engine::{Candidate, EngineConfig, InputState, KeyEvent, PinyinEngine};
pub use pinyin::{FuzzyConfig, ShuangpinScheme};
