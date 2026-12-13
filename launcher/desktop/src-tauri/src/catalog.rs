use reqwest::{Client, Url};
use serde::{de::DeserializeOwned, Deserialize, Serialize};
use std::collections::{HashMap, HashSet};
use std::sync::LazyLock;
use std::time::{Duration, Instant};
use tokio::sync::{Mutex, Semaphore};

const SORTS: &str =
    "https://apis.roblox.com/explore-api/v1/get-sorts?device=computer&country=all&sessionId=0";
const CHART: &str = "https://apis.roblox.com/explore-api/v1/get-sort-content?device=computer&country=all&sessionId=0";
const DEFAULT_CHART: &str = "top-playing-now";
const SEARCH: &str = "https://apis.roblox.com/search-api/omni-search?pageType=games&sessionId=0";
const GAMES: &str = "https://games.roblox.com/v1/games";
const VOTES: &str = "https://games.roblox.com/v1/games/votes";
const PROFILE_LIMIT: usize = 10;
const LIMIT: usize = 1_048_576;
const UNAVAILABLE: &str = "Could not reach Roblox. Try again in a moment.";
const BAD_RESPONSE: &str = "Roblox returned an unreadable game list.";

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

#[derive(Clone, Debug, Serialize)]
pub struct ChartCategory {
    id: String,
    name: String,
}

#[derive(Deserialize)]
struct Sorts {
    sorts: Vec<Sort>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Sort {
    sort_id: Option<String>,
    sort_display_name: Option<String>,
    content_type: Option<String>,
}

#[derive(Clone, Debug, Serialize)]
pub struct CatalogGame {
    place: String,
    universe: String,
    title: String,
    creator: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    playing: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    rating: Option<u8>,
    #[serde(skip_serializing_if = "Option::is_none")]
    description: Option<String>,
}

#[derive(Clone, Debug, Serialize)]
pub struct GameStats {
    universe: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    playing: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    rating: Option<u8>,
}

#[derive(Default, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Game {
    universe_id: Option<u64>,
    root_place_id: Option<u64>,
    name: Option<String>,
    creator_name: Option<String>,
    description: Option<String>,
    player_count: Option<u64>,
    total_up_votes: Option<u64>,
    total_down_votes: Option<u64>,
    is_sponsored: Option<bool>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Group {
    content_group_type: String,
    contents: Vec<Game>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Listings {
    games: Option<Vec<Game>>,
    search_results: Option<Vec<Group>>,
}

#[derive(Deserialize)]
struct Rows<T> {
    data: Vec<T>,
}

#[derive(Deserialize)]
struct Creator {
    name: Option<String>,
}

#[derive(Deserialize)]
struct RootPlace {
    id: Option<u64>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct ProfileGame {
    id: Option<u64>,
    root_place: Option<RootPlace>,
    name: Option<String>,
    creator: Option<Creator>,
    description: Option<String>,
    is_public: Option<bool>,
}

#[derive(Deserialize)]
struct Details {
    id: u64,
    playing: Option<u64>,
    creator: Option<Creator>,
    description: Option<String>,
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
    let profile = url.path().starts_with("/v2/users/");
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
    if profile && matches!(response.status().as_u16(), 401 | 403 | 404) {
        return Err("This profile’s game list is private or unavailable.".into());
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

fn clean(value: Option<&str>, limit: usize) -> String {
    value
        .unwrap_or_default()
        .split_whitespace()
        .collect::<Vec<_>>()
        .join(" ")
        .chars()
        .filter(|ch| !ch.is_control())
        .take(limit)
        .collect()
}

fn valid_category(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 96
        && id
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_'))
}

fn categories(response: Sorts) -> Vec<ChartCategory> {
    let mut seen = HashSet::new();
    response
        .sorts
        .into_iter()
        .filter(|sort| sort.content_type.as_deref() == Some("Games"))
        .filter_map(|sort| {
            let id = sort.sort_id?;
            let name = clean(sort.sort_display_name.as_deref(), 100);
            (valid_category(&id) && !name.is_empty() && seen.insert(id.clone()))
                .then_some(ChartCategory { id, name })
        })
        .take(32)
        .collect()
}

#[tauri::command]
pub async fn chart_categories() -> Result<Vec<ChartCategory>, String> {
    static CACHE: Mutex<Option<(Instant, Vec<ChartCategory>)>> = Mutex::const_new(None);
    tokio::time::timeout(Duration::from_secs(8), async {
        let mut cache = CACHE.lock().await;
        if let Some((_, items)) = cache
            .as_ref()
            .filter(|(at, _)| at.elapsed() < Duration::from_secs(60))
        {
            return Ok(items.clone());
        }
        let items = categories(get(Url::parse(SORTS).unwrap()).await?);
        if items.is_empty() {
            return Err(BAD_RESPONSE.into());
        }
        *cache = Some((Instant::now(), items.clone()));
        Ok(items)
    })
    .await
    .map_err(|_| UNAVAILABLE.to_owned())?
}

fn list_url(query: &str, category: &str) -> Result<Url, String> {
    if query.len() > 512 || query.chars().count() > 100 || query.chars().any(char::is_control) {
        return Err("Use a search term of up to 100 characters on one line.".into());
    }
    if query.is_empty() {
        if !valid_category(category) {
            return Err("Choose a valid Roblox chart.".into());
        }
        let mut url = Url::parse(CHART).unwrap();
        url.query_pairs_mut().append_pair("sortId", category);
        return Ok(url);
    }
    let mut url = Url::parse(SEARCH).unwrap();
    url.query_pairs_mut().append_pair("searchQuery", query);
    Ok(url)
}

fn select(list: Listings, chart: bool) -> Result<Vec<Game>, String> {
    let rows = if chart {
        list.games.ok_or(BAD_RESPONSE)?
    } else {
        list.search_results
            .ok_or(BAD_RESPONSE)?
            .into_iter()
            .filter(|group| group.content_group_type == "Game")
            .flat_map(|group| group.contents)
            .collect()
    };
    let mut seen = HashSet::new();
    Ok(rows
        .into_iter()
        .filter(|row| {
            row.is_sponsored != Some(true)
                && row.root_place_id.unwrap_or(0) > 0
                && row.name.as_deref().is_some_and(|s| !s.trim().is_empty())
                && row.universe_id.is_some_and(|id| id != 0 && seen.insert(id))
        })
        .take(40)
        .collect())
}

fn batch(endpoint: &str, ids: &[u64]) -> Url {
    let values = ids.iter().map(u64::to_string).collect::<Vec<_>>().join(",");
    Url::parse(&format!("{endpoint}?universeIds={values}")).unwrap()
}

async fn details(ids: &[u64]) -> Result<HashMap<u64, Details>, String> {
    let rows: Rows<Details> = get(batch(GAMES, ids)).await?;
    Ok(rows.data.into_iter().map(|d| (d.id, d)).collect())
}

fn assemble(rows: Vec<Game>, extra: HashMap<u64, Details>) -> Vec<CatalogGame> {
    rows.into_iter()
        .filter_map(|row| {
            let id = row.universe_id?;
            let info = extra.get(&id);
            let name = info
                .and_then(|d| d.creator.as_ref()?.name.as_deref())
                .filter(|s| !s.is_empty())
                .or(row.creator_name.as_deref());
            let description = clean(
                info.and_then(|d| d.description.as_deref())
                    .filter(|s| !s.is_empty())
                    .or(row.description.as_deref()),
                1500,
            );
            Some(CatalogGame {
                place: row.root_place_id?.to_string(),
                universe: id.to_string(),
                title: clean(row.name.as_deref(), 240),
                creator: clean(name, 128),
                playing: info.and_then(|d| d.playing).or(row.player_count),
                rating: percent(row.total_up_votes, row.total_down_votes),
                description: (!description.is_empty()).then_some(description),
            })
        })
        .collect()
}

async fn enrich(mut rows: Vec<Game>, with_votes: bool) -> Vec<CatalogGame> {
    if rows.is_empty() {
        return vec![];
    }
    let ids = rows
        .iter()
        .filter_map(|row| row.universe_id)
        .collect::<Vec<_>>();
    let wait = Duration::from_secs(3);
    let (extra, votes, _) = tokio::join!(
        tokio::time::timeout(wait, details(&ids)),
        async {
            if !with_votes {
                return None;
            }
            tokio::time::timeout(wait, get::<Rows<Votes>>(batch(VOTES, &ids)))
                .await
                .ok()?
                .ok()
        },
        tokio::time::timeout(
            Duration::from_millis(1500),
            crate::media::preload_icons(&ids)
        )
    );
    if let Some(votes) = votes {
        for row in &mut rows {
            if let Some(vote) = votes.data.iter().find(|v| Some(v.id) == row.universe_id) {
                row.total_up_votes = vote.up_votes;
                row.total_down_votes = vote.down_votes;
            }
        }
    }
    let extra = extra.ok().and_then(Result::ok).unwrap_or_default();
    assemble(rows, extra)
}

async fn discover(query: &str, category: &str) -> Result<Vec<CatalogGame>, String> {
    let list: Listings = get(list_url(query, category)?).await?;
    Ok(enrich(select(list, query.is_empty())?, false).await)
}

fn profile_url(user: &str, favorites: bool) -> Result<Url, String> {
    const INVALID: &str = "Select a valid Roblox profile.";
    if user.is_empty() || user.len() > 20 || !user.bytes().all(|b| b.is_ascii_digit()) {
        return Err(INVALID.into());
    }
    let id = user.parse::<u64>().ok().filter(|n| *n > 0).ok_or(INVALID)?;
    let endpoint = if favorites { "favorite/games" } else { "games" };
    Url::parse(&format!("https://games.roblox.com/v2/users/{id}/{endpoint}?accessFilter=Public&limit={PROFILE_LIMIT}&sortOrder=Desc"))
        .map_err(|_|INVALID.into())
}

fn profile_rows(response: Rows<ProfileGame>) -> Vec<Game> {
    let mut seen = HashSet::new();
    response
        .data
        .into_iter()
        .filter_map(|item| {
            let id = item.id.filter(|n| *n > 0)?;
            let place = item.root_place?.id.filter(|n| *n > 0)?;
            let name = item.name?;
            if item.is_public == Some(false) || name.trim().is_empty() || !seen.insert(id) {
                return None;
            }
            Some(Game {
                universe_id: Some(id),
                root_place_id: Some(place),
                name: Some(name),
                creator_name: item.creator.and_then(|c| c.name),
                description: item.description,
                ..Default::default()
            })
        })
        .take(PROFILE_LIMIT)
        .collect()
}

#[tauri::command]
pub async fn profile_games(user: String, favorites: bool) -> Result<Vec<CatalogGame>, String> {
    let url = profile_url(&user, favorites)?;
    tokio::time::timeout(Duration::from_secs(10), async {
        let rows = profile_rows(get(url).await?);
        Ok(enrich(rows, true).await)
    })
    .await
    .map_err(|_| UNAVAILABLE.to_owned())?
}

struct ChartPage {
    id: String,
    loaded: Instant,
    games: Vec<CatalogGame>,
}

#[tauri::command]
pub async fn catalog(
    query: String,
    refresh: Option<bool>,
    category: Option<String>,
) -> Result<Vec<CatalogGame>, String> {
    static CHARTS: Mutex<Vec<ChartPage>> = Mutex::const_new(Vec::new());
    let term = query.trim();
    let id = category
        .as_deref()
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .unwrap_or(DEFAULT_CHART);
    tokio::time::timeout(Duration::from_secs(10), async {
        if !term.is_empty() {
            return discover(term, id).await;
        }
        if refresh != Some(true) {
            let cache = CHARTS.lock().await;
            if let Some(page) = cache
                .iter()
                .find(|page| page.id == id && page.loaded.elapsed() < Duration::from_secs(60))
            {
                return Ok(page.games.clone());
            }
        }
        let games = discover("", id).await?;
        if !games.is_empty() {
            let mut cache = CHARTS.lock().await;
            cache.retain(|page| page.id != id && page.loaded.elapsed() < Duration::from_secs(60));
            if cache.len() >= 8 {
                cache.remove(0);
            }
            cache.push(ChartPage {
                id: id.to_owned(),
                loaded: Instant::now(),
                games: games.clone(),
            });
        }
        Ok(games)
    })
    .await
    .map_err(|_| UNAVAILABLE.to_owned())?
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
    fn encodes_the_search_term_as_a_single_parameter() {
        let term = "café & obby / 🎮?pageType=other";
        let url = list_url(term, DEFAULT_CHART).unwrap();
        assert_eq!(url.host_str(), Some("apis.roblox.com"));
        let fields: HashMap<_, _> = url.query_pairs().collect();
        assert_eq!(fields["searchQuery"], term);
        assert_eq!(fields["pageType"], "games");
        assert_eq!(
            list_url("", DEFAULT_CHART).unwrap().as_str(),
            format!("{CHART}&sortId=top-playing-now")
        );
        assert!(list_url("first\nsecond", DEFAULT_CHART).is_err());
        assert!(list_url(&"x".repeat(101), DEFAULT_CHART).is_err());
    }

    #[test]
    fn chart_categories_exclude_filters_duplicates_and_invalid_names() {
        let response = serde_json::from_str(
            r#"{"sorts":[
            {"contentType":"Filters","sortId":"filters","sortDisplayName":"Filter games"},
            {"contentType":"Games","sortId":"top-trending","sortDisplayName":" Top  Trending "},
            {"contentType":"Games","sortId":"top-trending","sortDisplayName":"Duplicate"},
            {"contentType":"Games","sortId":"missing","sortDisplayName":" "},
            {"contentType":"Games","sortId":"a&other=b","sortDisplayName":"Invalid"},
            {"contentType":"Games","sortId":"new-category","sortDisplayName":"New Category"}]}"#,
        )
        .unwrap();
        let rows = serde_json::to_value(categories(response)).unwrap();
        assert_eq!(
            rows,
            serde_json::json!([
                {"id":"top-trending","name":"Top Trending"},
                {"id":"new-category","name":"New Category"}
            ])
        );
    }

    #[test]
    fn category_only_affects_the_chart_and_cannot_modify_the_query() {
        let url = list_url("", "fun-with-friends").unwrap();
        let fields: HashMap<_, _> = url.query_pairs().collect();
        assert_eq!(fields["sortId"], "fun-with-friends");
        assert!(list_url("", "../games").is_err());
        assert!(list_url("", "top-trending&country=other").is_err());
        assert_eq!(
            list_url("obby", "top-trending"),
            list_url("obby", "up-and-coming")
        );
    }

    #[test]
    fn selects_unique_games_and_preserves_large_identifiers() {
        let data = serde_json::from_str(
            r#"{"searchResults":[
            {"contentGroupType":"Other","contents":[{"name":"No","universeId":5,"rootPlaceId":3}]},
            {"contentGroupType":"Game","contents":[
                {"name":" First   place ","universeId":21,"rootPlaceId":9007199254740993,"playerCount":53,"totalUpVotes":8,"totalDownVotes":1},
                {"name":"Duplicate","universeId":21,"rootPlaceId":88},
                {"name":"Sponsor","isSponsored":true,"universeId":99,"rootPlaceId":101},
                {"name":"No ID","universeId":42,"rootPlaceId":0}]},
            {"contentGroupType":"Game","contents":[{"name":"Next","universeId":22,"rootPlaceId":42,"creatorName":"Developer"}]}]}"#,
        ).unwrap();
        let entries = select(data, false).unwrap();
        let details: Details = serde_json::from_str(
            r#"{"id":21,"playing":77,"creator":{"name":"Example"},"description":"A short description"}"#,
        ).unwrap();
        let output =
            serde_json::to_value(assemble(entries, HashMap::from([(21, details)]))).unwrap();
        assert_eq!(output.as_array().unwrap().len(), 2);
        assert_eq!(output[0]["place"], "9007199254740993");
        assert_eq!(output[0]["universe"], "21");
        assert_eq!(output[0]["title"], "First place");
        assert_eq!(output[0]["playing"], 77);
        assert_eq!(output[0]["rating"], 89);
        assert_eq!(output[0]["creator"], "Example");
        assert_eq!(output[1]["creator"], "Developer");
        assert!(output[1].get("rating").is_none());
    }

    #[test]
    fn charts_preserve_order_without_enrichment() {
        let chart = serde_json::from_str(
            r#"{"games":[
            {"name":"One","playerCount":55,"rootPlaceId":2,"universeId":3},
            {"name":"Two","playerCount":11,"rootPlaceId":6,"universeId":4}]}"#,
        )
        .unwrap();
        let games = assemble(select(chart, true).unwrap(), HashMap::new());
        assert_eq!(games[0].universe, "3");
        assert_eq!(games[0].playing, Some(55));
        assert_eq!(games[1].universe, "4");
    }

    #[test]
    fn public_profile_requests_use_only_decimal_ids() {
        for bad in [
            "",
            "0",
            "-1",
            "+2",
            "/1",
            "2?",
            "3&x=4",
            "1/../2",
            "18446744073709551616",
        ] {
            assert!(profile_url(bad, true).is_err());
        }
        let games = profile_url("1", false).unwrap();
        assert_eq!(games.path(), "/v2/users/1/games");
        let favorites = profile_url("1", true).unwrap();
        assert_eq!(favorites.path(), "/v2/users/1/favorite/games");
        for url in [&games, &favorites] {
            let params: HashMap<_, _> = url.query_pairs().collect();
            assert_eq!(params["accessFilter"], "Public");
            assert!(params["limit"].parse::<usize>().unwrap() <= 12);
        }
    }

    #[test]
    fn public_profile_rows_ignore_unavailable_private_and_duplicate_games() {
        let response=serde_json::from_str(r#"{"data":[
            {"id":1,"rootPlace":{"id":7},"name":"Hidden","isPublic":false},
            {"id":2,"name":"Missing place"},
            {"id":3,"rootPlace":{"id":0},"name":"Invalid place"},
            {"id":4,"rootPlace":{"id":9007199254740993},"name":"Example","creator":{"name":"Studio"}},
            {"id":4,"rootPlace":{"id":5},"name":"Duplicate"}]}"#).unwrap();
        let games = assemble(profile_rows(response), HashMap::new());
        assert_eq!(games.len(), 1);
        assert_eq!(games[0].universe, "4");
        assert_eq!(games[0].place, "9007199254740993");
        assert_eq!(games[0].creator, "Studio");
        let empty = serde_json::from_str(r#"{"data":[]}"#).unwrap();
        assert!(profile_rows(empty).is_empty());
    }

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
