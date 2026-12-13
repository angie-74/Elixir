use base64::{engine::general_purpose::STANDARD, Engine};
use html_escape::decode_html_entities;
use image::{codecs::png::PngDecoder, DynamicImage, ImageFormat, ImageReader, Limits};
use quick_xml::{events::Event, Reader};
use regex::Regex;
use reqwest::{Client, Url};
use serde::Serialize;
use serde_json::Value;
use std::collections::{HashSet, VecDeque};
use std::fs::{self, File};
use std::io::{Cursor, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::LazyLock;
use std::time::{Duration, Instant};
use tokio::sync::{Mutex, Semaphore};
use tokio::time::timeout;

static CLIENT: LazyLock<Option<Client>> = LazyLock::new(|| {
    Client::builder()
        .https_only(true)
        .redirect(reqwest::redirect::Policy::none())
        .connect_timeout(Duration::from_secs(3))
        .timeout(Duration::from_secs(5))
        .user_agent("Elixir Desktop")
        .build()
        .ok()
});

pub(crate) async fn fetch(url: &str, limit: usize) -> Option<Vec<u8>> {
    let mut response = CLIENT.as_ref()?.get(url).send().await.ok()?;
    if !response.status().is_success() || response.content_length().unwrap_or(0) > limit as u64 {
        return None;
    }
    let mut bytes = Vec::new();
    while let Some(chunk) = response.chunk().await.ok()? {
        if chunk.len() > limit - bytes.len() {
            return None;
        }
        bytes.extend_from_slice(&chunk);
    }
    Some(bytes)
}

fn id(text: &str) -> Option<u64> {
    if text.is_empty() {
        return Some(0);
    }
    if text.len() > 20 || !text.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    text.parse().ok()
}

fn image_url(data: &Value, universe: u64, banner: bool) -> Option<&str> {
    for game in data["data"].as_array()? {
        let (images, size) = if banner {
            if game["universeId"].as_u64() != Some(universe) || !game["error"].is_null() {
                continue;
            }
            let Some(images) = game["thumbnails"].as_array() else {
                continue;
            };
            (images.as_slice(), "/768/432/")
        } else {
            if game["targetId"].as_u64() != Some(universe) {
                continue;
            }
            (std::slice::from_ref(game), "/256/256/")
        };
        for image in images {
            if image["state"] != "Completed" || image["targetId"].as_u64().unwrap_or(0) == 0 {
                continue;
            }
            let Some(raw) = image["imageUrl"].as_str() else {
                continue;
            };
            if !safe(raw, "https://tr.rbxcdn.com/") {
                continue;
            }
            if Url::parse(raw).is_ok_and(|url| url.path().contains(size)) {
                return Some(raw);
            }
        }
    }
    None
}

pub(crate) fn png(bytes: Vec<u8>, banner: bool) -> Option<Vec<u8>> {
    let format = image::guess_format(&bytes).ok()?;
    let mut limits = Limits::default();
    limits.max_image_width = Some(1024);
    limits.max_image_height = Some(1024);
    limits.max_alloc = Some(16 * 1024 * 1024);
    let image = match format {
        ImageFormat::Png => {
            let decoder = PngDecoder::with_limits(Cursor::new(&bytes), limits).ok()?;
            if decoder.is_apng().ok()? {
                return None;
            }
            DynamicImage::from_decoder(decoder).ok()?
        }
        ImageFormat::Jpeg => {
            let mut reader = ImageReader::with_format(Cursor::new(&bytes), format);
            reader.limits(limits);
            reader.decode().ok()?
        }
        _ => return None,
    }
    .into_rgba8();
    if (banner && image.dimensions() != (768, 432))
        || (!banner && (image.width() != image.height() || image.width() < 32))
    {
        return None;
    }
    let first = image.get_pixel(0, 0);
    if image
        .pixels()
        .all(|p| p == first || p[3] == 0 && first[3] == 0)
    {
        return None;
    }
    if format == ImageFormat::Png {
        return Some(bytes);
    }
    let mut out = Cursor::new(Vec::new());
    image.write_to(&mut out, ImageFormat::Png).ok()?;
    Some(out.into_inner())
}

fn cached(path: &Path, banner: bool, limit: usize) -> Option<(Vec<u8>, bool)> {
    let file = File::open(path).ok()?;
    let info = file.metadata().ok()?;
    if !info.is_file() || info.len() > limit as u64 {
        return None;
    }
    let mut data = Vec::new();
    file.take(limit as u64 + 1).read_to_end(&mut data).ok()?;
    if data.len() > limit {
        return None;
    }
    let fresh = info
        .modified()
        .ok()?
        .elapsed()
        .is_ok_and(|age| age.as_secs() < 86400);
    Some((png(data, banner)?, fresh))
}

fn store(path: &Path, data: &[u8]) {
    static NEXT: AtomicU64 = AtomicU64::new(0);
    let Some(dir) = path.parent() else {
        return;
    };
    if fs::create_dir_all(dir).is_err() {
        return;
    }
    let temp = dir.join(format!(
        ".art-{}-{}.tmp",
        std::process::id(),
        NEXT.fetch_add(1, Ordering::Relaxed)
    ));
    let Ok(mut file) = File::create_new(&temp) else {
        return;
    };
    let written = file.write_all(data).is_ok();
    drop(file);
    if !written || fs::rename(&temp, path).is_err() {
        let _ = fs::remove_file(temp);
    }
}

async fn metadata(url: &str) -> Option<Value> {
    serde_json::from_slice(&fetch(url, 65536).await?).ok()
}

static COVERS: Mutex<VecDeque<(Instant, Value)>> = Mutex::const_new(VecDeque::new());

pub async fn preload_icons(ids: &[u64]) {
    let keys = ids
        .iter()
        .take(40)
        .map(u64::to_string)
        .collect::<Vec<_>>()
        .join(",");
    let url = format!("https://thumbnails.roblox.com/v1/games/icons?universeIds={keys}&returnPolicy=PlaceHolder&size=256x256&format=Png&isCircular=false");
    if let Some(icons) = metadata(&url).await {
        let mut cache = COVERS.lock().await;
        cache.push_front((Instant::now(), icons));
        cache.truncate(4);
    }
}

async fn image_source(universe: u64, banner: bool) -> Option<String> {
    if !banner {
        let cache = COVERS.lock().await;
        for (time, batch) in cache.iter() {
            if time.elapsed() < Duration::from_secs(300) {
                if let Some(url) = image_url(batch, universe, false) {
                    return Some(url.to_owned());
                }
            }
        }
    }
    let url = if banner {
        format!("https://thumbnails.roblox.com/v1/games/multiget/thumbnails?universeIds={universe}&countPerUniverse=3&defaults=false&size=768x432&format=Png&isCircular=false")
    } else {
        format!("https://thumbnails.roblox.com/v1/games/icons?universeIds={universe}&returnPolicy=PlaceHolder&size=256x256&format=Png&isCircular=false")
    };
    image_url(&metadata(&url).await?, universe, banner).map(str::to_owned)
}

async fn download(
    universe: u64,
    banner: bool,
    path: Option<PathBuf>,
    limit: usize,
) -> Option<Vec<u8>> {
    let url = image_source(universe, banner).await?;
    let data = fetch(&url, limit).await?;
    tokio::task::spawn_blocking(move || {
        let bytes = png(data, banner)?;
        if bytes.len() > limit {
            return None;
        }
        if let Some(path) = path {
            store(&path, &bytes);
        }
        Some(bytes)
    })
    .await
    .ok()?
}

async fn picture(root: &Path, universe: &str, place: &str, kind: &str) -> Option<String> {
    static SLOTS: Semaphore = Semaphore::const_new(4);
    let (mut universe, place) = (id(universe)?, id(place)?);
    if universe == 0 && place == 0 {
        return None;
    }
    let persist = matches!(kind, "icon" | "banner");
    let (banner, folder, limit) = match kind {
        "icon" | "catalog-icon" => (false, root.join("activity/icons"), 2 << 20),
        "banner" | "catalog-banner" => (true, root.join("cache/banners"), 4 << 20),
        _ => return None,
    };
    let _slot = SLOTS.acquire().await.ok()?;
    let deadline = tokio::time::Instant::now() + Duration::from_secs(8);
    if universe == 0 && !banner {
        universe = lookup(place).await?;
    }
    let file = if universe == 0 {
        format!("place-{place}.png")
    } else {
        format!("{universe}.png")
    };
    let path = folder.join(file);
    let cache = path.clone();
    let old = tokio::task::spawn_blocking(move || cached(&cache, banner, limit))
        .await
        .ok()
        .flatten();
    let data = if matches!(old, Some((_, true))) {
        old?.0
    } else {
        let fresh = tokio::time::timeout_at(deadline, async {
            if universe == 0 {
                universe = lookup(place).await?;
            }
            download(universe, banner, persist.then_some(path), limit).await
        })
        .await
        .ok()
        .flatten();
        fresh.or_else(|| old.map(|(bytes, _)| bytes))?
    };
    Some(format!("data:image/png;base64,{}", STANDARD.encode(data)))
}

async fn lookup(place: u64) -> Option<u64> {
    metadata(&format!(
        "https://apis.roblox.com/universes/v1/places/{place}/universe"
    ))
    .await?["universeId"]
        .as_u64()
        .filter(|id| *id != 0)
}

#[tauri::command]
pub async fn artwork(
    state: tauri::State<'_, crate::Bridge>,
    universe: String,
    place: String,
    kind: String,
) -> Result<Option<String>, String> {
    Ok(timeout(
        Duration::from_secs(15),
        picture(&state.root, &universe, &place, &kind),
    )
    .await
    .ok()
    .flatten())
}

const NEWSROOM: &str = "https://corp.roblox.com/newsroom";
const ABOUT: &str = "https://about.roblox.com";
const ANNOUNCEMENTS: &str = "https://devforum.roblox.com/c/updates/announcements/36";
const UPDATES: &str = "https://devforum.roblox.com/c/updates/45";
const TOPICS: &str = "https://devforum.roblox.com/t/";
const STATUS: &str = "https://status.roblox.com/";
const GOOGLE: &str = "https://news.google.com/rss/search?q=Roblox&hl=en-US&gl=US&ceid=US:en";
const FEEDS: [(&str, &str, &str); 5] = [
    ("Newsroom", "Roblox Newsroom", NEWSROOM),
    ("Announcements", "Roblox announcements", ANNOUNCEMENTS),
    (
        "DevForum",
        "Roblox Developer Forum",
        "https://devforum.roblox.com/",
    ),
    ("Status", "Check Roblox status", STATUS),
    (
        "Google News",
        "Roblox on Google News",
        "https://news.google.com/search?q=Roblox",
    ),
];

#[derive(Clone, Serialize, Debug)]
pub struct Story {
    source: &'static str,
    title: String,
    url: String,
    urgent: bool,
}

fn clean(text: &str) -> String {
    let mut title = text.split_whitespace().collect::<Vec<_>>().join(" ");
    if let Some((cut, _)) = title.char_indices().nth(240) {
        title.truncate(cut);
        title.push('…');
    }
    title
}

fn safe(url: &str, prefix: &str) -> bool {
    url.len() <= 4096
        && url.starts_with(prefix)
        && !url
            .chars()
            .any(|c| c.is_control() || c.is_whitespace() || matches!(c, '\\' | '"' | '<' | '>'))
        && Url::parse(url).is_ok_and(|u| u.as_str().starts_with(prefix))
}

fn forum(text: &str, source: &'static str) -> Vec<Story> {
    let Ok(json) = serde_json::from_str::<Value>(text) else {
        return vec![];
    };
    let Some(items) = json["topic_list"]["topics"].as_array() else {
        return vec![];
    };
    items
        .iter()
        .filter_map(|item| {
            if item["pinned"] == true || item["visible"] == false {
                return None;
            }
            let id = item["id"].as_u64().filter(|n| *n != 0)?;
            let title = clean(item["title"].as_str()?);
            (!title.is_empty()).then(|| Story {
                source,
                title,
                url: format!("{TOPICS}{id}"),
                urgent: false,
            })
        })
        .take(60)
        .collect()
}

fn rss(text: &str, source: &'static str) -> Vec<Story> {
    let mut reader = Reader::from_str(text);
    let mut stories = Vec::new();
    let mut entry = None;
    loop {
        match reader.read_event() {
            Ok(Event::Start(tag)) if tag.name().as_ref() == b"item" => {
                entry = Some((String::new(), String::new()))
            }
            Ok(Event::Start(tag))
                if entry.is_some() && matches!(tag.name().as_ref(), b"link" | b"title") =>
            {
                let Ok(raw) = reader.read_text(tag.name()) else {
                    return vec![];
                };
                let raw = raw.trim();
                let value = raw
                    .strip_prefix("<![CDATA[")
                    .and_then(|s| s.strip_suffix("]]>"))
                    .map(str::to_owned)
                    .unwrap_or_else(|| decode_html_entities(raw).into_owned());
                if let Some((title, url)) = &mut entry {
                    if tag.name().as_ref() == b"title" {
                        *title = clean(&value);
                    } else {
                        *url = value;
                    }
                }
            }
            Ok(Event::End(tag)) if tag.name().as_ref() == b"item" => {
                let Some((title, mut url)) = entry.take() else {
                    continue;
                };
                if title.is_empty() {
                    continue;
                }
                if source == "DevForum" {
                    if !safe(&url, TOPICS) {
                        continue;
                    }
                    let Some(number) =
                        id(url.trim_end_matches('/').rsplit('/').next().unwrap_or(""))
                            .filter(|n| *n != 0)
                    else {
                        continue;
                    };
                    url = format!("{TOPICS}{number}");
                } else if !safe(&url, "https://news.google.com/rss/articles/") {
                    continue;
                }
                stories.push(Story {
                    source,
                    title,
                    url,
                    urgent: false,
                });
                if stories.len() >= 60 {
                    break;
                }
            }
            Ok(Event::DocType(_)) | Err(_) => return vec![],
            Ok(Event::Eof) => break,
            _ => {}
        }
    }
    stories
}

fn html(text: &str, status: bool) -> Vec<Story> {
    static HIDDEN: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(r"(?is)<script\b[^>]*>.*?</script>|<style\b[^>]*>.*?</style>|<!--.*?-->")
            .unwrap()
    });
    static LINKS: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(r#"(?is)<a\b[^>]*?\bhref\s*=\s*["'](/[^"']+)["'][^>]*>(.*?)</a>"#).unwrap()
    });
    static HEADING: LazyLock<Regex> =
        LazyLock::new(|| Regex::new(r"(?is)<h[23]\b[^>]*>(.*?)</h[23]>").unwrap());
    static BAR: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(r#"(?is)<strong\b[^>]*\bid=["']statusbar_text["'][^>]*>(.*?)</strong>"#).unwrap()
    });
    static HISTORY: LazyLock<Regex> =
        LazyLock::new(|| Regex::new(r#"(?i)data-section-type\s*=\s*["']history["']"#).unwrap());
    static TAGS: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"<[^>]*>").unwrap());
    let plain = |t: &str| clean(&decode_html_entities(&TAGS.replace_all(t, "")));
    let body = HIDDEN.replace_all(text, "");
    let past = HISTORY.find(&body).map(|m| m.start()).unwrap_or(usize::MAX);
    let mut items = Vec::new();
    if let Some(bar) = BAR.captures(&body).filter(|_| status) {
        let title = plain(&bar[1]);
        let lower = title.to_lowercase();
        let urgent = ["outage", "disruption", "degraded", "performance issue"]
            .iter()
            .any(|s| lower.contains(s));
        if !title.is_empty() {
            items.push(Story {
                source: "Status",
                title,
                url: STATUS.to_owned(),
                urgent,
            });
        }
    }
    for link in LINKS.captures_iter(&body) {
        let path = decode_html_entities(&link[1]);
        if status {
            let url = format!("{STATUS}{}", path.trim_start_matches('/'));
            let incident = safe(&url, "https://status.roblox.com/pages/incident/");
            if !incident && !safe(&url, "https://status.roblox.com/pages/maintenance/") {
                continue;
            }
            let mut title = plain(&link[2]);
            if title.is_empty() {
                continue;
            }
            let history = link.get(0).unwrap().start() > past;
            if history {
                title = format!("Past event · {title}");
            }
            items.push(Story {
                source: "Status",
                title,
                url,
                urgent: incident && !history,
            });
        } else {
            let url = format!("{ABOUT}{path}");
            if !safe(&url, "https://about.roblox.com/newsroom/") {
                continue;
            }
            let Some(heading) = HEADING.captures(&link[2]) else {
                continue;
            };
            let title = plain(&heading[1]);
            if !title.is_empty() {
                items.push(Story {
                    source: "Newsroom",
                    title,
                    url,
                    urgent: false,
                });
            }
        }
        if items.len() >= 60 {
            break;
        }
    }
    items
}

fn status_json(body: &str) -> Vec<Story> {
    let Ok(json) = serde_json::from_str::<Value>(body) else {
        return vec![];
    };
    let mut stories = Vec::new();
    let title = clean(json["status"]["description"].as_str().unwrap_or(""));
    if !title.is_empty() {
        let urgent = matches!(
            json["status"]["indicator"].as_str(),
            Some("major" | "critical")
        );
        stories.push(Story {
            source: "Status",
            title,
            url: STATUS.into(),
            urgent,
        });
    }
    for key in ["incidents", "scheduled_maintenances"] {
        let Some(rows) = json[key].as_array() else {
            continue;
        };
        for row in rows.iter().take(60) {
            let id = row["id"].as_str().unwrap_or("");
            let mut title = clean(row["name"].as_str().unwrap_or(""));
            if title.is_empty()
                || id.is_empty()
                || id.len() > 128
                || !id.bytes().all(|b| b.is_ascii_alphanumeric())
            {
                continue;
            }
            let stage = row["status"].as_str().unwrap_or("");
            let urgent = key == "incidents"
                && matches!(stage, "investigating" | "identified" | "monitoring");
            if !stage.is_empty() {
                title = clean(&format!("{title} ({})", stage.replace('_', " ")));
            }
            stories.push(Story {
                source: "Status",
                title,
                url: format!("{STATUS}incidents/{id}"),
                urgent,
            });
        }
    }
    stories
}

async fn read(url: &str, parse: impl FnOnce(&str) -> Vec<Story>) -> Vec<Story> {
    let Some(bytes) = fetch(url, 2_000_000).await else {
        return vec![];
    };
    std::str::from_utf8(&bytes).map(parse).unwrap_or_default()
}

async fn feed(source: &'static str) -> Vec<Story> {
    match source {
        "Newsroom" => {
            let items = read(NEWSROOM, |s| html(s, false)).await;
            if items.is_empty() {
                read("https://about.roblox.com/newsroom", |s| html(s, false)).await
            } else {
                items
            }
        }
        "Status" => {
            let mut items =
                read("https://status.roblox.com/api/v2/summary.json", status_json).await;
            if items.is_empty() {
                return read(STATUS, |s| html(s, true)).await;
            }
            let (a, b, c) = tokio::join!(
                read(
                    "https://status.roblox.com/api/v2/incidents/unresolved.json",
                    status_json
                ),
                read(
                    "https://status.roblox.com/api/v2/scheduled-maintenances.json",
                    status_json
                ),
                read(
                    "https://status.roblox.com/api/v2/incidents.json",
                    status_json
                )
            );
            items.extend(a);
            items.extend(b);
            items.extend(c);
            items
        }
        "Google News" => read(GOOGLE, |s| rss(s, source)).await,
        _ => {
            let category = if source == "DevForum" {
                UPDATES
            } else {
                ANNOUNCEMENTS
            };
            let items = read(&format!("{category}.json"), |s| forum(s, source)).await;
            if items.is_empty() && category == UPDATES {
                read(&format!("{UPDATES}.rss"), |s| rss(s, source)).await
            } else {
                items
            }
        }
    }
}

fn combine(mut groups: [Vec<Story>; 5]) -> Vec<Story> {
    let mut seen = HashSet::new();
    for (group, (source, title, url)) in groups.iter_mut().zip(FEEDS) {
        group.sort_by_key(|s| !s.urgent);
        let mut count = 0;
        group.retain(|s| {
            if count >= 6 || !seen.insert(s.url.clone()) {
                return false;
            }
            count += 1;
            true
        });
        if group.is_empty() {
            group.push(Story {
                source,
                title: title.into(),
                url: url.into(),
                urgent: false,
            });
        }
    }
    let mut result = Vec::new();
    for index in 0..6 {
        result.extend(groups.iter().filter_map(|g| g.get(index).cloned()));
    }
    if let Some(index) = result.iter().position(|item| item.urgent) {
        result[..=index].rotate_right(1);
    }
    result
}

#[tauri::command]
pub async fn news(refresh: Option<bool>) -> Vec<Story> {
    static CACHE: Mutex<Option<(Instant, Vec<Story>)>> = Mutex::const_new(None);
    let mut cache = CACHE.lock().await;
    if let Some((_, items)) = cache
        .as_ref()
        .filter(|(when, _)| refresh != Some(true) && when.elapsed() < Duration::from_secs(60))
    {
        return items.clone();
    }
    let (a, b, c, d, e) = tokio::join!(
        feed("Newsroom"),
        feed("Announcements"),
        feed("DevForum"),
        feed("Status"),
        feed("Google News")
    );
    let items = combine([a, b, c, d, e]);
    *cache = Some((Instant::now(), items.clone()));
    items
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn deduplicates_forum_topics_and_interleaves_fallbacks() {
        let topics = forum(
            r#"{"topic_list":{"topics":[{"id":1,"title":"Pinned","pinned":true},
            {"id":2,"title":"Launch"},{"id":3,"title":"Hidden","visible":false}]}}"#,
            "Announcements",
        );
        let updates = rss(
            r#"<rss><channel>
            <item><title>Duplicate</title><link>https://devforum.roblox.com/t/launch/2</link></item>
            <item><title><![CDATA[New features]]></title><link>https://devforum.roblox.com/t/new/4/</link></item>
            </channel></rss>"#,
            "DevForum",
        );
        let items = combine([vec![], topics, updates, vec![], vec![]]);
        assert_eq!(items.len(), 5);
        assert_eq!(items[1].title, "Launch");
        assert_eq!(items[2].title, "New features");
        assert_eq!(items[2].url, "https://devforum.roblox.com/t/4");
        assert_eq!(combine(Default::default()).len(), 5);
    }

    #[test]
    fn only_permitted_feed_links_leave_the_launcher() {
        let items = rss(
            r#"<rss><channel>
            <item><title>Games &amp; more</title><link>https://news.google.com/rss/articles/a?x=1&amp;y=2</link></item>
            <item><title>Wrong origin</title><link>https://news.google.com.invalid/rss/articles/a</link></item>
            <item><title>Wrong path</title><link>https://news.google.com/rss/articles/../test</link></item>
            <item><title>Local</title><link>file:///C:/x</link></item></channel></rss>"#,
            "Google News",
        );
        assert_eq!(items.len(), 1);
        assert_eq!(items[0].title, "Games & more");
        assert!(items[0].url.ends_with("?x=1&y=2"));
        assert!(rss("<!DOCTYPE rss><item><title>X</title><link>https://news.google.com/rss/articles/1</link></item>","Google News").is_empty());
        let press = html(
            r#"<script><a href="/newsroom/hidden"><h3>Ignored</h3></a></script>
            <a href="/newsroom/2026/12/a"><img src="ignored"><h3>First <b>story</b></h3></a>"#,
            false,
        );
        assert_eq!(press.len(), 1);
        assert_eq!(press[0].title, "First story");
    }

    #[test]
    fn current_incidents_precede_other_news() {
        let mut items = html(
            r#"<strong id="statusbar_text">Available</strong>
            <div data-section-type="history"><a href="/pages/incident/old">Outage</a></div>"#,
            true,
        );
        assert_eq!(items[1].title, "Past event · Outage");
        assert!(!items[1].urgent);
        items.extend(status_json(
            r#"{"incidents":[{"id":"a","name":"Error","status":"identified"},
            {"id":"a","name":"Duplicate","status":"resolved"},{"id":"../","name":"Invalid"}]}"#,
        ));
        let items = combine([vec![], vec![], vec![], items, vec![]]);
        assert!(items[0].urgent);
        assert_eq!(items[0].title, "Error (identified)");
        assert_eq!(items.iter().filter(|s| s.source == "Status").count(), 3);
    }

    #[test]
    fn artwork_rejects_unknown_origins_ids_and_sizes() {
        for raw in ["../1", "-2", "1/2", " 1", "+2", "18446744073709551616"] {
            assert_eq!(id(raw), None);
        }
        let metadata = json!({"data":[{"universeId":42,"thumbnails":[
            {"targetId":1,"state":"Completed","imageUrl":"https://tr.rbxcdn.com.invalid/768/432/x"},
            {"targetId":1,"state":"Pending","imageUrl":"https://tr.rbxcdn.com/768/432/other"},
            {"targetId":1,"state":"Completed","imageUrl":"https://tr.rbxcdn.com/256/256/other"},
            {"targetId":1,"state":"Completed","imageUrl":"https://tr.rbxcdn.com/768/432/x"}]}]});
        assert_eq!(
            image_url(&metadata, 42, true),
            Some("https://tr.rbxcdn.com/768/432/x")
        );
        assert!(image_url(&metadata, 43, true).is_none());
        assert!(image_url(&metadata, 42, false).is_none());
    }

    #[tokio::test]
    async fn picks_the_requested_game_from_a_batch() {
        let rows = json!({"data":[
            {"targetId":15,"state":"Completed","imageUrl":"https://tr.rbxcdn.com/256/256/a"},
            {"targetId":81,"state":"Completed","imageUrl":"https://tr.rbxcdn.com/256/256/b"}
        ]});
        COVERS.lock().await.push_front((Instant::now(), rows));
        assert_eq!(image_source(81, false).await.as_deref(), Some("https://tr.rbxcdn.com/256/256/b"));
    }

    #[tokio::test]
    async fn validates_local_icons_and_reuses_the_activity_cache() {
        let mut image = image::RgbImage::new(64, 64);
        let encode = |source: &image::RgbImage| {
            let mut bytes = Cursor::new(Vec::new());
            source.write_to(&mut bytes, ImageFormat::Png).unwrap();
            bytes.into_inner()
        };
        assert!(png(encode(&image), false).is_none());
        image.put_pixel(0, 0, image::Rgb([255, 255, 255]));
        let bytes = encode(&image);
        assert!(png(bytes.clone(), true).is_none());
        let root = std::env::temp_dir().join(format!(
            "elixir-media-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let path = root.join("activity/icons/42.png");
        store(&path, &bytes);
        assert!(cached(&path, false, bytes.len() - 1).is_none());
        let result = picture(&root, "42", "0", "icon").await;
        fs::remove_dir_all(root).unwrap();
        assert_eq!(
            result,
            Some(format!("data:image/png;base64,{}", STANDARD.encode(bytes)))
        );
    }
}
