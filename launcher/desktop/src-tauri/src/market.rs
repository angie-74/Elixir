use crate::media::{fetch, png};
use base64::{engine::general_purpose::STANDARD, Engine};
use reqwest::Url;
use serde::Serialize;
use serde_json::Value;
use std::{collections::HashSet, time::Duration};
use tokio::{sync::Semaphore, task::JoinSet};

const COUNT: usize = 20;
const UNAVAILABLE: &str = "Could not load Roblox Marketplace. Try again in a moment.";

#[derive(Serialize)]
pub struct Item {
    id: String,
    name: String,
    creator: String,
    price: Option<u64>,
    kind: &'static str,
}

#[derive(Serialize)]
pub struct ItemImage {
    id: String,
    image: String,
}

fn kind(asset: u64) -> &'static str {
    match asset {
        2 | 64 => "T-shirt",
        8 => "Hat",
        11 | 65 => "Shirt",
        12 | 66 => "Pants",
        17 | 79 => "Head",
        18 => "Face",
        19 => "Gear",
        41 => "Hair",
        42 => "Face accessory",
        43 => "Neck accessory",
        44 => "Shoulder accessory",
        45 => "Front accessory",
        46 => "Back accessory",
        47 => "Waist accessory",
        24 | 48..=56 | 78 => "Animation",
        61 => "Emote",
        67 => "Jacket",
        68 => "Sweater",
        69 => "Shorts",
        70 | 71 => "Shoes",
        72 => "Dress or skirt",
        88..=90 => "Makeup",
        _ => "Avatar item",
    }
}

fn field(value: &Value) -> String {
    value
        .as_str()
        .unwrap_or("")
        .trim()
        .chars()
        .filter(|c| !c.is_control())
        .take(180)
        .collect()
}

fn listings(rows: &[Value]) -> Vec<Item> {
    let mut seen = HashSet::new();
    rows.iter()
        .filter_map(|row| {
            let id = row["id"].as_u64()?;
            let name = field(&row["name"]);
            if id == 0 || row["itemType"] != "Asset" || name.is_empty() || !seen.insert(id) {
                return None;
            }
            let price = match row["priceStatus"].as_str() {
                Some("Free") => Some(0),
                Some("Off Sale" | "OffSale" | "No Resellers" | "NoResellers") => None,
                _ => row["price"].as_u64(),
            };
            Some(Item {
                id: id.to_string(),
                name,
                price,
                creator: field(&row["creatorName"]),
                kind: kind(row["assetType"].as_u64().unwrap_or_default()),
            })
        })
        .take(COUNT)
        .collect()
}

async fn data(url: &str) -> Result<Vec<Value>, String> {
    let bytes = fetch(url, 512 * 1024).await.ok_or(UNAVAILABLE)?;
    #[derive(serde::Deserialize)]
    struct Page {
        data: Vec<Value>,
    }
    serde_json::from_slice::<Page>(&bytes)
        .map(|p| p.data)
        .map_err(|_| UNAVAILABLE.into())
}

#[tauri::command]
pub async fn marketplace(query: String) -> Result<Vec<Item>, String> {
    let term = query.trim();
    if term.len() > 400 || term.chars().count() > 100 || term.chars().any(char::is_control) {
        return Err("Enter a search term of up to 100 characters on one line.".into());
    }
    let mut url = Url::parse("https://catalog.roblox.com/v1/search/items/details?Category=1&Limit=30&IncludeNotForSale=true").unwrap();
    if term.is_empty() {
        url.query_pairs_mut()
            .append_pair("SortType", "1")
            .append_pair("SortAggregation", "3");
    } else {
        url.query_pairs_mut().append_pair("Keyword", term);
    }
    Ok(listings(&data(url.as_str()).await?))
}

fn thumbnail(item: &Value) -> Option<(String, Url)> {
    if item["state"] != "Completed" {
        return None;
    }
    let id = item["targetId"].as_u64()?.to_string();
    let url = Url::parse(item["imageUrl"].as_str()?).ok()?;
    (url.scheme() == "https"
        && url.host_str() == Some("tr.rbxcdn.com")
        && url.port().is_none()
        && url.username().is_empty()
        && url.password().is_none()
        && url.path().contains("/150/150/"))
    .then_some((id, url))
}

#[tauri::command]
pub async fn item_images(ids: Vec<String>) -> Result<Vec<ItemImage>, String> {
    static DOWNLOADS: Semaphore = Semaphore::const_new(5);
    let mut requested: HashSet<String> = ids
        .into_iter()
        .filter(|id| {
            id.len() <= 20
                && id
                    .parse::<u64>()
                    .is_ok_and(|n| n > 0 && n.to_string() == *id)
        })
        .take(COUNT)
        .collect();
    if requested.is_empty() {
        return Ok(vec![]);
    }
    let batch = requested
        .iter()
        .map(String::as_str)
        .collect::<Vec<_>>()
        .join(",");
    let url = format!("https://thumbnails.roblox.com/v1/assets?assetIds={batch}&size=150x150&format=Png&isCircular=false");
    let mut jobs = JoinSet::new();
    for (id, url) in data(&url).await?.iter().filter_map(thumbnail) {
        if !requested.remove(&id) {
            continue;
        }
        jobs.spawn(async move {
            let _slot = DOWNLOADS.acquire().await.ok()?;
            let bytes = fetch(url.as_str(), 192 * 1024).await?;
            let image = png(bytes, false)?;
            if image.len() > 192 * 1024 {
                return None;
            }
            Some(ItemImage {
                id,
                image: format!("data:image/png;base64,{}", STANDARD.encode(image)),
            })
        });
    }
    let mut images = Vec::new();
    let deadline = tokio::time::Instant::now() + Duration::from_secs(8);
    while let Ok(Some(result)) = tokio::time::timeout_at(deadline, jobs.join_next()).await {
        if let Ok(Some(image)) = result {
            images.push(image);
        }
    }
    Ok(images)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn returns_assets_only_and_distinguishes_free_from_unavailable() {
        let rows = listings(&[
            json!({"itemType":"Bundle","id":11,"name":"Bundle"}),
            json!({"itemType":"Asset","id":11,"name":"Hat","assetType":8,"priceStatus":"Free"}),
            json!({"itemType":"Asset","id":11,"name":"Duplicate"}),
            json!({"itemType":"Asset","id":12,"name":"Retired","priceStatus":"Off Sale","price":0}),
            json!({"itemType":"Asset","id":13,"name":"Hair","price":55}),
        ]);
        assert_eq!(rows.len(), 3);
        assert_eq!(rows[0].id, "11");
        assert_eq!(rows[0].price, Some(0));
        assert_eq!(rows[1].price, None);
        assert_eq!(rows[2].price, Some(55));
    }

    #[test]
    fn thumbnails_must_be_complete_and_from_roblox() {
        let row = |state: &str, url: &str| json!({"state":state,"targetId":42,"imageUrl":url});
        let valid = "https://tr.rbxcdn.com/hash/150/150/Hat/Png/noFilter";
        assert_eq!(thumbnail(&row("Completed", valid)).unwrap().0, "42");
        assert!(thumbnail(&row("Pending", valid)).is_none());
        assert!(thumbnail(&row("Completed", "https://tr.rbxcdn.com.example/150/150/x")).is_none());
        assert!(thumbnail(&row("Completed", "https://tr.rbxcdn.com/32/32/x")).is_none());
    }
}
