use crate::media::CLIENT;
use reqwest::Url;
use serde::{de::DeserializeOwned, Deserialize, Serialize};
use std::collections::{HashMap, HashSet};
use std::time::{Duration, Instant};
use tokio::sync::{Mutex, Semaphore};

const GAMES: &str = "https://games.roblox.com/v1/games";
const VOTES: &str = "https://games.roblox.com/v1/games/votes";
const LIMIT: usize = 1_048_576;
const UNAVAILABLE: &str = "Could not reach Roblox. Try again in a moment.";
const BAD_RESPONSE: &str = "Roblox returned an unreadable game list.";

#[derive(Clone, Debug, Serialize)]
pub struct GameStats {
    universe: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    playing: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    rating: Option<u8>,
}

#[derive(Deserialize)]
struct Rows<T> {
    data: Vec<T>,
}

#[derive(Deserialize)]
struct Details {
    id: u64,
    playing: Option<u64>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Votes {
    id: u64,
    up_votes: Option<u64>,
    down_votes: Option<u64>,
}

async fn get<T: DeserializeOwned>(url: Url) -> Result<T, String> {
    static SLOTS: Semaphore = Semaphore::const_new(5);
    let _permit = SLOTS.acquire().await.map_err(|_| UNAVAILABLE)?;
    let mut response = CLIENT
        .as_ref()
        .ok_or(UNAVAILABLE)?
        .get(url)
        .send()
        .await
        .map_err(|_| UNAVAILABLE)?;
    if response.status().as_u16() == 429 {
        return Err("Roblox is limiting requests. Wait a moment before trying again.".into());
    }
    if !response.status().is_success() {
        return Err(UNAVAILABLE.into());
    }
    if response.content_length().unwrap_or(0) > LIMIT as u64 {
        return Err(BAD_RESPONSE.into());
    }
    let mut data = Vec::new();
    while let Some(chunk) = response.chunk().await.map_err(|_| UNAVAILABLE)? {
        if chunk.len() > LIMIT - data.len() {
            return Err(BAD_RESPONSE.into());
        }
        data.extend_from_slice(&chunk);
    }
    serde_json::from_slice(&data).map_err(|_| BAD_RESPONSE.into())
}

fn percent(up: Option<u64>, down: Option<u64>) -> Option<u8> {
    let up = u128::from(up?);
    let total = up + u128::from(down?);
    (total != 0).then(|| ((100 * up + total / 2) / total) as u8)
}

fn batch(endpoint: &str, ids: &[u64]) -> Url {
    let values = ids.iter().map(u64::to_string).collect::<Vec<_>>().join(",");
    Url::parse(&format!("{endpoint}?universeIds={values}")).unwrap()
}

async fn details(ids: &[u64]) -> Result<HashMap<u64, Details>, String> {
    let rows: Rows<Details> = get(batch(GAMES, ids)).await?;
    Ok(rows.data.into_iter().map(|d| (d.id, d)).collect())
}

fn universe_ids(values: &[String]) -> Vec<u64> {
    let mut seen = HashSet::new();
    values
        .iter()
        .filter(|s| s.len() <= 20 && s.bytes().all(|c| c.is_ascii_digit()))
        .filter_map(|s| s.parse::<u64>().ok())
        .filter(|id| *id != 0 && seen.insert(*id))
        .take(20)
        .collect()
}

async fn stats(ids: &[u64]) -> Result<Vec<GameStats>, String> {
    let (players, votes) = tokio::join!(details(ids), get::<Rows<Votes>>(batch(VOTES, ids)));
    if players.is_err() && votes.is_err() {
        return Err(UNAVAILABLE.into());
    }
    let players = players.unwrap_or_default();
    let ratings = votes
        .into_iter()
        .flat_map(|r| r.data)
        .map(|v| (v.id, percent(v.up_votes, v.down_votes)))
        .collect::<HashMap<_, _>>();
    Ok(ids
        .iter()
        .map(|id| GameStats {
            universe: id.to_string(),
            playing: players.get(id).and_then(|d| d.playing),
            rating: ratings.get(id).copied().flatten(),
        })
        .collect())
}

#[tauri::command]
pub async fn game_stats(universes: Vec<String>) -> Result<Vec<GameStats>, String> {
    static CACHE: Mutex<Option<(Instant, Vec<u64>, Vec<GameStats>)>> = Mutex::const_new(None);
    let ids = universe_ids(&universes);
    if ids.is_empty() {
        return Ok(vec![]);
    }
    tokio::time::timeout(Duration::from_secs(8), async {
        let mut cache = CACHE.lock().await;
        if let Some((_, _, rows)) = cache
            .as_ref()
            .filter(|(time, keys, _)| *keys == ids && time.elapsed() < Duration::from_secs(30))
        {
            return Ok(rows.clone());
        }
        let rows = stats(&ids).await?;
        *cache = Some((Instant::now(), ids, rows.clone()));
        Ok(rows)
    })
    .await
    .map_err(|_| UNAVAILABLE.to_owned())?
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn limits_stats_to_twenty_valid_unique_games() {
        let mut ids: Vec<String> = ["0", "-1", "1&other=2", "4", "04", "1"]
            .map(String::from)
            .to_vec();
        ids.extend((1..100).map(|n| n.to_string()));
        let input = universe_ids(&ids);
        assert_eq!(input.len(), 20);
        assert_eq!(&input[..3], &[4, 1, 2]);
        assert_eq!(percent(None, Some(0)), None);
        assert_eq!(percent(Some(0), Some(0)), None);
        assert_eq!(percent(Some(0), Some(7)), Some(0));
        assert_eq!(percent(Some(u64::MAX), Some(u64::MAX)), Some(50));
    }
}
