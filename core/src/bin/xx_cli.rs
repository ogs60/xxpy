//! 终端交互式拼音打字测试工具 (`cargo run --bin xx-cli`)

use std::io::{self, BufRead, Write};

use xiaoxiong_core::{InputState, KeyEvent, PinyinEngine};

fn main() {
    let mut engine = PinyinEngine::new();
    let mut committed_buffer = String::new();

    println!("=== 小熊拼音 Core CLI 测试台 ===");
    println!("已加载内置词库: {} 条", engine.dictionary().total_entries());
    println!("用法示例:");
    println!("  直接输入字母并回车模拟按键流 (如: xiaoxiongpinyin<space> 或 changan)");
    println!("  特殊指令: :bs (退格) | :sp (空格上屏) | :pu/:pd (翻页) | :a1..:a5 (选联想词) | :en (切中英文) | :clear | :q");
    println!();

    let stdin = io::stdin();
    let mut stdout = io::stdout();

    loop {
        print!("xx> ");
        let _ = stdout.flush();

        let mut line = String::new();
        if stdin.lock().read_line(&mut line).unwrap_or(0) == 0 {
            break;
        }
        let cmd = line.trim_end_matches(&['\r', '\n'][..]);

        match cmd {
            ":q" | ":quit" | ":exit" => break,
            ":clear" => {
                engine.clear_context();
                committed_buffer.clear();
                println!("[已清空]");
                continue;
            }
            ":bs" => {
                let st = engine.process_key(KeyEvent::Backspace);
                print_state(&st, &mut committed_buffer);
                continue;
            }
            ":sp" => {
                let st = engine.process_key(KeyEvent::Space);
                print_state(&st, &mut committed_buffer);
                continue;
            }
            ":pu" => {
                let st = engine.process_key(KeyEvent::PageUp);
                print_state(&st, &mut committed_buffer);
                continue;
            }
            ":pd" => {
                let st = engine.process_key(KeyEvent::PageDown);
                print_state(&st, &mut committed_buffer);
                continue;
            }
            ":en" => {
                let st = engine.process_key(KeyEvent::ToggleEnglish);
                print_state(&st, &mut committed_buffer);
                continue;
            }
            "" => {
                let st = engine.process_key(KeyEvent::Space);
                print_state(&st, &mut committed_buffer);
                continue;
            }
            s if s.starts_with(":a") && s.len() == 3 => {
                if let Some(d) = s.chars().nth(2).and_then(|c| c.to_digit(10)) {
                    if d >= 1 {
                        let st = engine.process_key(KeyEvent::SelectAssociation((d - 1) as usize));
                        print_state(&st, &mut committed_buffer);
                        continue;
                    }
                }
            }
            _ => {}
        }

        // 支持在输入串中附带 <space> / <enter> 便于快速测试
        let tokens = cmd.replace("<space>", " ");
        let mut last_state = engine.state();
        for ch in tokens.chars() {
            let ev = if ch == ' ' {
                KeyEvent::Space
            } else {
                KeyEvent::Char(ch)
            };
            last_state = engine.process_key(ev);
            if let Some(ref c) = last_state.committed_text {
                committed_buffer.push_str(c);
            }
        }
        print_state_only(&last_state, &committed_buffer);
    }
}

fn print_state(st: &InputState, committed_buffer: &mut String) {
    if let Some(ref c) = st.committed_text {
        committed_buffer.push_str(c);
    }
    print_state_only(st, committed_buffer);
}

fn print_state_only(st: &InputState, committed_buffer: &str) {
    let mode = if st.chinese_mode { "中" } else { "英" };
    println!("模式: [{mode}] | 已上屏: \"{committed_buffer}\"");
    if !st.preedit.is_empty() {
        println!(
            "拼音: {} (第 {}/{} 页, 共 {} 项)",
            st.preedit,
            st.page + 1,
            st.total_pages.max(1),
            st.total_candidates
        );
        let items: Vec<String> = st
            .candidates
            .iter()
            .enumerate()
            .map(|(i, c)| {
                let mark = if i == st.highlighted_index { "*" } else { "" };
                if c.annotation.is_empty() {
                    format!("{}{}.{}", mark, i + 1, c.text)
                } else {
                    format!("{}{}.{}({})", mark, i + 1, c.text, c.annotation)
                }
            })
            .collect();
        println!("候选: {}", items.join("  "));
    } else if !st.associations.is_empty() {
        let items: Vec<String> = st
            .associations
            .iter()
            .enumerate()
            .map(|(i, c)| format!(":a{}.{}", i + 1, c.text))
            .collect();
        println!("联想: {}", items.join("  "));
    }
    println!();
}
