// SPDX-License-Identifier: GPL-3.0-or-later

//! Replay harness: types a labelled corpus (engine-rs/eval/label_corpus.py) as Telex or VNI keys
//! through the key processor, the way the uinput modes of the addon apply its output (commits
//! replace the shown word, a rewrite deletes the earlier words first, Enter keeps what is shown),
//! and counts the words that come out wrong.
//!
//!   replay run   CORPUS [--config default|user|bamboo|off] [--split test|dev|all]
//!                       [--tier typed|doc|all] [--worst N] [--errors FILE] [--vni]
//!                       [--tone-after-vowel] [--expect segments,words,max-errors]
//!   replay keys  CORPUS OUT        writes the keystrokes of every segment (one line each, for
//!                                  other engines)
//!   replay score CORPUS OUTPUTS [--split ..] [--tier ..] [--worst N] [--name NAME]
//!                                  scores the text another engine produced for those keystrokes
//!   replay bench CORPUS            latency of process_key over the corpus keystrokes
//!
//! Every Vietnamese word is typed with the first spelling (tone key last, then other orders)
//! that the plain engine renders back to the word; words with no such spelling are left out and
//! counted as "untypeable".

use lotus_engine::dictionary::Dictionary;
use lotus_engine::input_method::cached_input_method;
use lotus_engine::key_processor::{KeyProcessor, Options, Shared};
use lotus_engine::types::{key_state, BracketTransformMode, InputMethodId, W2uMode};
use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, RwLock};
use std::time::Instant;

const VOWELS: [([char; 6], &str); 12] = [
    (['a', 'á', 'à', 'ả', 'ã', 'ạ'], "a"),
    (['ă', 'ắ', 'ằ', 'ẳ', 'ẵ', 'ặ'], "aw"),
    (['â', 'ấ', 'ầ', 'ẩ', 'ẫ', 'ậ'], "aa"),
    (['e', 'é', 'è', 'ẻ', 'ẽ', 'ẹ'], "e"),
    (['ê', 'ế', 'ề', 'ể', 'ễ', 'ệ'], "ee"),
    (['i', 'í', 'ì', 'ỉ', 'ĩ', 'ị'], "i"),
    (['o', 'ó', 'ò', 'ỏ', 'õ', 'ọ'], "o"),
    (['ô', 'ố', 'ồ', 'ổ', 'ỗ', 'ộ'], "oo"),
    (['ơ', 'ớ', 'ờ', 'ở', 'ỡ', 'ợ'], "ow"),
    (['u', 'ú', 'ù', 'ủ', 'ũ', 'ụ'], "u"),
    (['ư', 'ứ', 'ừ', 'ử', 'ữ', 'ự'], "uw"),
    (['y', 'ý', 'ỳ', 'ỷ', 'ỹ', 'ỵ'], "y"),
];
const TONE_KEYS: [char; 6] = ['\0', 's', 'f', 'r', 'x', 'j'];

fn lower(c: char) -> char {
    c.to_lowercase().next().unwrap_or(c)
}

/// (Telex keys of the letter without its tone, tone index) for a lowercase letter.
fn letter_keys(c: char) -> Option<(&'static str, usize)> {
    if c == 'đ' {
        return Some(("dd", 0));
    }
    for (forms, keys) in VOWELS.iter() {
        if let Some(t) = forms.iter().position(|&f| f == c) {
            return Some((keys, t));
        }
    }
    None
}

fn is_vn_letter(c: char) -> bool {
    let l = lower(c);
    !l.is_ascii() && letter_keys(l).is_some()
}

fn is_letter(c: char) -> bool {
    c.is_ascii_alphabetic() || is_vn_letter(c)
}

/// Tone-placement-free form of a word ("hòa" == "hoà"), lowercase: letters without tone + tone.
fn canon(word: &[char]) -> String {
    let mut base = String::new();
    let mut tone = 0;
    for &c in word {
        let l = lower(c);
        match letter_keys(l) {
            Some((_, t)) if l != 'đ' => {
                let forms = VOWELS.iter().find(|(f, _)| f.contains(&l)).unwrap().0;
                base.push(forms[0]);
                if t != 0 {
                    tone = t;
                }
            }
            _ => base.push(c),
        }
    }
    base.push(TONE_KEYS[tone]);
    base
}

/// Try tone-last and tone-after-vowel spellings in the requested order.
fn candidates(word: &[char], vni: bool, after_vowel: bool) -> Vec<Vec<char>> {
    let letters: Vec<char> = word.iter().map(|&c| lower(c)).collect();
    let all_caps = word.len() > 1 && word.iter().all(|&c| !c.is_alphabetic() || c.is_uppercase());
    // Keys for each letter and the tone.
    let mut per_letter: Vec<(Vec<char>, bool)> = Vec::new(); // (keys, is vowel)
    let mut tone = 0;
    for &l in &letters {
        match letter_keys(l) {
            Some((keys, t)) => {
                if t != 0 {
                    tone = t;
                }
                let keys = if vni {
                    match keys {
                        "dd" => "d9",
                        "aw" => "a8",
                        "aa" => "a6",
                        "ee" => "e6",
                        "oo" => "o6",
                        "ow" => "o7",
                        "uw" => "u7",
                        _ => keys,
                    }
                } else {
                    keys
                };
                per_letter.push((keys.chars().collect(), l != 'đ'));
            }
            None => per_letter.push((vec![l], false)),
        }
    }
    let cased = |keys: &[Vec<char>], tone_key: Option<(usize, char)>| -> Vec<char> {
        // keys[i] are the keys of letter i; the tone key goes after letter tone_key.0.
        let mut out = Vec::new();
        for (i, k) in keys.iter().enumerate() {
            let upper = word[i].is_uppercase();
            for (j, &c) in k.iter().enumerate() {
                out.push(if all_caps || (upper && j == 0) { c.to_ascii_uppercase() } else { c });
            }
            if let Some((at, t)) = tone_key {
                if at == i {
                    out.push(if all_caps { t.to_ascii_uppercase() } else { t });
                }
            }
        }
        out
    };
    let keys: Vec<Vec<char>> = per_letter.iter().map(|(k, _)| k.clone()).collect();
    let last = keys.len() - 1;
    let last_vowel = per_letter.iter().rposition(|(_, v)| *v).unwrap_or(last);
    let tone_char = if vni { char::from(b'0' + tone as u8) } else { TONE_KEYS[tone] };
    let mut out = Vec::new();
    let with_tone = |at: usize| if tone == 0 { None } else { Some((at, tone_char)) };
    let mut positions = [last, last_vowel];
    if after_vowel {
        positions.reverse();
    }
    let mut short = keys.clone();
    let horn = if vni { '7' } else { 'w' };
    for i in 0..short.len().saturating_sub(1) {
        if short[i] == ['u', horn] && short[i + 1] == ['o', horn] {
            short[i].pop();
        }
    }
    for spelling in [&keys, &short] {
        for pos in positions {
            out.push(cased(spelling, with_tone(pos)));
        }
    }
    out.dedup();
    out
}

#[derive(Clone, Copy, PartialEq)]
enum Config {
    Default,
    User,
    /// The user's config with AutoNonVnRestore and SpellCheck back on.
    UserRestore,
    Bamboo,
    Off,
}

fn options(config: Config) -> Options {
    let mut o =
        Options { bracket_transform: Some(BracketTransformMode::Disabled), ..Default::default() };
    match config {
        Config::Default => {
            o.english_restore = true;
            o.auto_non_vn_restore = true;
            o.spell_check_with_dicts = true;
            o.modern_style = true;
            o.macro_enabled = true;
            o.w2u = Some(W2uMode::NonStart);
        }
        Config::User | Config::UserRestore => {
            o.english_restore = true;
            o.auto_non_vn_restore = config == Config::UserRestore;
            o.spell_check_with_dicts = config == Config::UserRestore;
            o.modern_style = false;
            o.macro_enabled = false;
            o.w2u = Some(W2uMode::Disabled);
        }
        Config::Bamboo => {
            // bamboo-core with fcitx5-bamboo's wrapper (what ibus-bamboo runs, minus its UI
            // layer): invalid words go back to the keys, no English restore.
            o.english_restore = false;
            o.auto_non_vn_restore = true;
            o.spell_check_with_dicts = true;
            o.modern_style = false;
            o.macro_enabled = false;
            o.w2u = Some(W2uMode::NonStart);
        }
        Config::Off => {
            o.english_restore = false;
            o.auto_non_vn_restore = false;
            o.spell_check_with_dicts = false;
            o.macro_enabled = false;
            o.w2u = Some(W2uMode::Disabled);
        }
    }
    o
}

fn config_of(args: &[String]) -> Config {
    match arg(args, "--config").as_deref() {
        Some("user") => Config::User,
        Some("user-restore") => Config::UserRestore,
        Some("bamboo") => Config::Bamboo,
        Some("off") => Config::Off,
        _ => Config::Default,
    }
}

fn dictionary() -> Shared<Dictionary> {
    let path = concat!(env!("CARGO_MANIFEST_DIR"), "/../data/dictionaries/vietnamese.cm.dict");
    let mut d = Dictionary::default();
    d.load_from_text(&std::fs::read(path).expect("dictionary"));
    Arc::new(RwLock::new(d))
}

fn key_event(c: char) -> (u32, u32) {
    let shifted = c.is_ascii_uppercase() || "~!@#$%^&*()_+{}|:\"<>?".contains(c);
    (c as u32, if shifted { key_state::SHIFT } else { 0 })
}

/// What the uinput modes leave on screen for a run of keys, ended by Enter.
/// The addon runs the restore at Enter (`--no-enter-fix` models the addon before it did).
/// `--tone-after-vowel`: type the tone key right after the vowels ("Vieejt"), not last ("Vieetj").
static ENTER_FIX: AtomicBool = AtomicBool::new(true);

#[derive(Default)]
struct Screen {
    committed: Vec<char>,
    preedit: Vec<char>,
}

impl Screen {
    /// Replaces the last `before` characters by `commit`.
    fn replace_tail(&mut self, before: &[char], commit: &[char]) {
        if self.committed.ends_with(before) {
            self.committed.truncate(self.committed.len() - before.len());
        } else {
            // The engine asked to delete text that is not there: count it as damage.
            self.committed.push('\u{FFFD}');
        }
        self.preedit.clear();
        self.committed.extend_from_slice(commit);
    }

    fn key(&mut self, p: &mut KeyProcessor, c: char) {
        let (kv, st) = key_event(c);
        let processed = p.process_key(kv, st);
        let commit = p.take_commit();
        if !commit.is_empty() || (processed && p.preedit().is_empty() && !self.preedit.is_empty()) {
            self.replace_tail(&p.take_rewritten_before(), &commit);
            if !processed {
                self.committed.push(c);
            }
        } else if processed {
            self.preedit = p.preedit().to_vec();
        } else {
            self.committed.append(&mut self.preedit);
            self.committed.push(c);
        }
    }

    /// Enter: the shown text stays, the engine starts over.
    fn enter(&mut self, p: &mut KeyProcessor) -> Vec<char> {
        if ENTER_FIX.load(Ordering::Relaxed) && p.end_word() {
            let commit = p.take_commit();
            self.replace_tail(&p.take_rewritten_before(), &commit);
        }
        let _ = p.take_commit();
        p.reset();
        p.forget_context();
        let mut out = std::mem::take(&mut self.committed);
        out.append(&mut self.preedit);
        out
    }

    /// Types `keys`, then Enter; the text left on screen.
    fn type_line(p: &mut KeyProcessor, keys: &[char]) -> String {
        let mut screen = Screen::default();
        for &c in keys {
            screen.key(p, c);
        }
        screen.enter(p).into_iter().collect()
    }
}

struct Row {
    split: String,
    source: String,
    tier: String,
    id: String,
    labels: Vec<char>,
    text: String,
}

fn read_corpus(path: &str) -> Vec<Row> {
    std::fs::read_to_string(path)
        .expect("corpus")
        .lines()
        .filter(|l| !l.starts_with('#') && !l.is_empty())
        .map(|l| {
            let f: Vec<&str> = l.splitn(6, '\t').collect();
            assert_eq!(f.len(), 6, "bad corpus row: {l}");
            assert!(matches!(f[0], "dev" | "test") && !f[5].is_empty(), "bad row: {l}");
            assert!(f[4].chars().all(|c| "veco".contains(c)), "bad labels: {l}");
            assert_eq!(f[4].len(), f[5].split(' ').count(), "label count: {l}");
            Row {
                split: f[0].into(),
                source: f[1].into(),
                tier: f[2].into(),
                id: f[3].into(),
                labels: f[4].chars().collect(),
                text: f[5].into(),
            }
        })
        .collect()
}

/// Keystrokes for the corpus, with a cache of verified spellings.
struct Typist {
    method: InputMethodId,
    after_vowel: bool,
    dict: Shared<Dictionary>,
    cache: HashMap<Vec<char>, Option<Vec<char>>>,
    untypeable: HashMap<String, usize>,
}

impl Typist {
    fn processor(&self, config: Config) -> KeyProcessor {
        let mut p = KeyProcessor::new(cached_input_method(self.method).clone(), true);
        p.set_options(options(config));
        p.set_dictionary(Some(self.dict.clone()));
        p.set_rewrite_allowed(true);
        p
    }

    fn word_keys(&mut self, word: &[char]) -> Option<Vec<char>> {
        if let Some(k) = self.cache.get(word) {
            return k.clone();
        }
        let mut found = None;
        for cand in candidates(word, self.method == InputMethodId::Vni, self.after_vowel) {
            let mut p = self.processor(Config::Off);
            let mut s = Screen::default();
            for &c in &cand {
                s.key(&mut p, c);
            }
            s.key(&mut p, ' ');
            let out = s.enter(&mut p);
            let typed = &out[..word.len().min(out.len())];
            if out.len() == word.len() + 1 && (typed == word || canon(typed) == canon(word)) {
                found = Some(cand);
                break;
            }
        }
        self.cache.insert(word.to_vec(), found.clone());
        found
    }

    /// Keys of a segment; None when a Vietnamese word in it cannot be typed.
    fn segment_keys(&mut self, text: &str) -> Option<Vec<char>> {
        let chars: Vec<char> = text.chars().collect();
        let mut keys = Vec::new();
        let mut i = 0;
        while i < chars.len() {
            if is_letter(chars[i]) {
                let start = i;
                while i < chars.len() && is_letter(chars[i]) {
                    i += 1;
                }
                let word = &chars[start..i];
                if word.iter().any(|&c| is_vn_letter(c)) {
                    match self.word_keys(word) {
                        Some(k) => keys.extend(k),
                        None => {
                            *self.untypeable.entry(word.iter().collect()).or_default() += 1;
                            return None;
                        }
                    }
                } else {
                    keys.extend_from_slice(word);
                }
            } else {
                keys.push(chars[i]);
                i += 1;
            }
        }
        Some(keys)
    }
}

#[derive(Clone)]
struct Err {
    label: char,
    kind: &'static str,
    expected: String,
    got: String,
    context: String,
    id: String,
    eol: bool,
}

fn classify(label: char, expected: &str, got: &str) -> &'static str {
    let has_vn = |s: &str| s.chars().any(is_vn_letter);
    match label {
        'v' if !has_vn(got) && has_vn(expected) => "vn->en",
        'v' => "vn-mangled",
        'e' if has_vn(got) => "en->vn",
        'e' => "en-mangled",
        'c' => "code-mangled",
        _ => "other-mangled",
    }
}

fn same_word(expected: &str, got: &str) -> bool {
    if expected == got {
        return true;
    }
    let e: Vec<char> = expected.chars().collect();
    let g: Vec<char> = got.chars().collect();
    e.len() == g.len() && e.iter().any(|&c| is_vn_letter(c)) && canon(&e) == canon(&g)
}

#[derive(Default)]
struct Tally {
    words: HashMap<char, usize>,
    errors: Vec<Err>,
    segments: usize,
    skipped_segments: usize,
}

fn score_row(t: &mut Tally, row: &Row, out: &str) {
    let exp: Vec<&str> = row.text.split(' ').collect();
    let got: Vec<&str> = out.split(' ').collect();
    for &l in row.labels.iter().filter(|&&l| l != 'o') {
        *t.words.entry(l).or_default() += 1;
    }
    if exp.len() != got.len() {
        // Spaces moved: blame every letter token that differs by position up to the first gap.
        t.errors.push(Err {
            label: 'x',
            kind: "split",
            expected: row.text.clone(),
            got: out.into(),
            context: row.text.clone(),
            id: row.id.clone(),
            eol: false,
        });
        return;
    }
    for (i, (&e, &g)) in exp.iter().zip(&got).enumerate() {
        let l = row.labels.get(i).copied().unwrap_or('o');
        if !same_word(e, g) {
            let lo = i.saturating_sub(3);
            let hi = (i + 3).min(exp.len());
            t.errors.push(Err {
                label: l,
                kind: classify(l, e, g),
                expected: e.into(),
                got: g.into(),
                context: format!("{}  =>  {}", exp[lo..hi].join(" "), got[lo..hi].join(" ")),
                id: row.id.clone(),
                eol: i + 1 == exp.len(),
            });
        }
    }
}

fn report(name: &str, t: &Tally, worst: usize, errors_file: Option<&str>) {
    let n = |l: char| *t.words.get(&l).unwrap_or(&0);
    let total = n('v') + n('e') + n('c');
    assert!(total > 0, "no words scored");
    let count = |k: &str| t.errors.iter().filter(|e| e.kind == k).count();
    let per_k = |c: usize, d: usize| if d == 0 { 0.0 } else { 1000.0 * c as f64 / d as f64 };
    println!("== {name}");
    println!(
        "segments {} (skipped {} with untypeable words), words {total} (vn {}, en {}, code {})",
        t.segments,
        t.skipped_segments,
        n('v'),
        n('e'),
        n('c')
    );
    let vn_en = count("vn->en");
    let vn_m = count("vn-mangled");
    let en_vn = count("en->vn");
    let en_m = count("en-mangled");
    let code = count("code-mangled");
    let split = count("split") + count("other-mangled");
    println!("{:<34}{:>7}{:>14}{:>16}", "error", "count", "per 1k words", "per 1k of class");
    for (label, c, d) in [
        ("Vietnamese restored to English", vn_en, n('v')),
        ("Vietnamese otherwise mangled", vn_m, n('v')),
        ("English turned Vietnamese", en_vn, n('e')),
        ("English otherwise mangled", en_m, n('e')),
        ("code token mangled", code, n('c')),
        ("other (spacing/punctuation)", split, total),
    ] {
        println!("{label:<34}{c:>7}{:>14.2}{:>16.2}", per_k(c, total), per_k(c, d));
    }
    let all = t.errors.len();
    println!("{:<34}{:>7}{:>14.2}", "TOTAL", all, per_k(all, total));
    let mut groups: HashMap<(String, String, &str), (usize, String)> = HashMap::new();
    for e in &t.errors {
        let key = (e.expected.clone(), e.got.clone(), e.kind);
        groups.entry(key).or_insert((0, e.context.clone())).0 += 1;
    }
    let mut g: Vec<_> = groups.into_iter().collect();
    g.sort_by(|a, b| b.1 .0.cmp(&a.1 .0).then(a.0.cmp(&b.0)));
    if worst > 0 {
        println!("-- worst {worst} (count, kind, expected -> got, context)");
        for ((e, got, k), (c, ctx)) in g.iter().take(worst) {
            println!("{c:>4} {k:<13} {e:?} -> {got:?}   | {ctx}");
        }
    }
    if let Some(path) = errors_file {
        let mut s = String::new();
        for e in &t.errors {
            let eol = if e.eol { "eol" } else { "mid" };
            s.push_str(&format!(
                "{}\t{}\t{}\t{}\t{}\t{eol}\t{}\n",
                e.kind, e.label, e.expected, e.got, e.id, e.context
            ));
        }
        std::fs::write(path, s).unwrap();
    }
}

fn arg(args: &[String], name: &str) -> Option<String> {
    args.iter().position(|a| a == name).and_then(|i| args.get(i + 1).cloned())
}

fn selected<'a>(rows: &'a [Row], args: &[String]) -> Vec<(usize, &'a Row)> {
    let split = arg(args, "--split").unwrap_or_else(|| "test".into());
    let tier = arg(args, "--tier").unwrap_or_else(|| "all".into());
    let source = arg(args, "--source");
    rows.iter()
        .enumerate()
        .filter(|(_, r)| split == "all" || r.split == split)
        .filter(|(_, r)| tier == "all" || r.tier == tier)
        .filter(|(_, r)| source.as_deref().is_none_or(|s| r.source == s))
        .collect()
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let cmd = args.get(1).map(String::as_str).unwrap_or("");
    let mut typist = Typist {
        method: if args.iter().any(|a| a == "--vni") {
            InputMethodId::Vni
        } else {
            InputMethodId::Telex
        },
        after_vowel: args.iter().any(|a| a == "--tone-after-vowel"),
        dict: dictionary(),
        cache: HashMap::new(),
        untypeable: HashMap::new(),
    };
    if cmd == "type" {
        // replay type [--config X] [--raw] TEXT...: the output for each text (Telex keys unless
        // --raw).
        let raw = args.iter().any(|a| a == "--raw");
        let mut p = typist.processor(config_of(&args));
        let mut skip = false;
        for a in &args[2..] {
            if skip || matches!(a.as_str(), "--raw" | "--vni" | "--tone-after-vowel") {
                skip = false;
                continue;
            }
            if a == "--config" {
                skip = true;
                continue;
            }
            let keys: Vec<char> =
                if raw { a.chars().collect() } else { typist.segment_keys(a).unwrap_or_default() };
            let out = Screen::type_line(&mut p, &keys);
            let status = if out == *a { "ok " } else { "BAD" };
            println!("{status} | {} -> {out}", keys.iter().collect::<String>());
        }
        return;
    }
    let rows = read_corpus(args.get(2).expect("corpus path"));
    if args.iter().any(|a| a == "--no-enter-fix") {
        ENTER_FIX.store(false, Ordering::Relaxed);
    }
    let worst: usize = arg(&args, "--worst").map_or(50, |w| w.parse().unwrap());
    match cmd {
        "keys" => {
            let mut s = String::new();
            for r in &rows {
                match typist.segment_keys(&r.text) {
                    Some(k) => s.extend(k),
                    None => s.push('\u{1}'),
                }
                s.push('\n');
            }
            std::fs::write(&args[3], s).unwrap();
        }
        "run" => {
            let mut p = typist.processor(config_of(&args));
            let mut t = Tally::default();
            for (_, r) in selected(&rows, &args) {
                let Some(keys) = typist.segment_keys(&r.text) else {
                    t.skipped_segments += 1;
                    continue;
                };
                t.segments += 1;
                score_row(&mut t, r, &Screen::type_line(&mut p, &keys));
            }
            let name = arg(&args, "--name").unwrap_or_else(|| {
                format!("vanh ({})", arg(&args, "--config").unwrap_or("default".into()))
            });
            report(&name, &t, worst, arg(&args, "--errors").as_deref());
            let mut u: Vec<_> = typist.untypeable.iter().collect();
            u.sort_by(|a, b| b.1.cmp(a.1).then(a.0.cmp(b.0)));
            let top: Vec<String> = u.iter().take(10).map(|(w, c)| format!("{w}:{c}")).collect();
            println!("untypeable words: {} ({})", u.len(), top.join(" "));
            if let Some(expected) = arg(&args, "--expect") {
                let counts: Vec<usize> = expected.split(',').map(|s| s.parse().unwrap()).collect();
                assert_eq!(counts.len(), 3, "expected segments,words,max-errors");
                assert_eq!(t.skipped_segments, 0, "skipped sentences");
                assert_eq!(t.segments, counts[0], "sentence count");
                assert_eq!(t.words.values().sum::<usize>(), counts[1], "word count");
                assert!(t.errors.len() <= counts[2], "error budget exceeded");
            }
        }
        "score" => {
            let outputs = std::fs::read_to_string(&args[3]).unwrap();
            let outputs: Vec<&str> = outputs.lines().collect();
            assert_eq!(outputs.len(), rows.len(), "one output line per corpus row");
            let mut t = Tally::default();
            for (i, r) in selected(&rows, &args) {
                if outputs[i].starts_with('\u{1}') {
                    t.skipped_segments += 1;
                    continue;
                }
                t.segments += 1;
                score_row(&mut t, r, outputs[i]);
            }
            let name = arg(&args, "--name").unwrap_or("external".into());
            report(&name, &t, worst, arg(&args, "--errors").as_deref());
        }
        "bench" => {
            let all: Vec<Vec<char>> =
                rows.iter().filter_map(|r| typist.segment_keys(&r.text)).collect();
            let mut p = typist.processor(config_of(&args));
            let mut lat: Vec<u64> = Vec::new();
            let (mut letter_ns, mut letter_n, mut other_ns, mut other_n) = (0u64, 0u64, 0u64, 0u64);
            for _ in 0..2 {
                lat.clear();
                (letter_ns, letter_n, other_ns, other_n) = (0, 0, 0, 0);
                for keys in &all {
                    let mut s = Screen::default();
                    for &c in keys {
                        let t0 = Instant::now();
                        let (kv, st) = key_event(c);
                        p.process_key(kv, st);
                        let _ = p.take_commit();
                        let _ = p.take_rewritten_before();
                        let ns = t0.elapsed().as_nanos() as u64;
                        if c.is_ascii_alphabetic() {
                            letter_ns += ns;
                            letter_n += 1;
                        } else {
                            other_ns += ns;
                            other_n += 1;
                        }
                        lat.push(ns);
                    }
                    let _ = s.enter(&mut p);
                }
            }
            lat.sort_unstable();
            let q = |f: f64| lat[((lat.len() as f64 - 1.0) * f) as usize] as f64 / 1000.0;
            let mean = lat.iter().sum::<u64>() as f64 / lat.len() as f64 / 1000.0;
            println!(
                "keys {} mean {mean:.2}us p50 {:.2}us p99 {:.2}us p99.9 {:.2}us max {:.2}us",
                lat.len(),
                q(0.5),
                q(0.99),
                q(0.999),
                q(1.0)
            );
            println!(
                "  letters {letter_n} mean {:.2}us, other keys {other_n} mean {:.2}us",
                letter_ns as f64 / letter_n as f64 / 1000.0,
                other_ns as f64 / other_n as f64 / 1000.0
            );
        }
        _ => eprintln!("usage: replay run|keys|score|bench CORPUS ..."),
    }
}
