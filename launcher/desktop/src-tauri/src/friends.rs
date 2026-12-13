use base64::{engine::general_purpose::STANDARD, Engine};
use image::{ImageFormat, ImageReader, Limits};
use reqwest::{Client, RequestBuilder, Url};
use serde::Serialize;
use serde_json::{json, Value};
use std::{
    collections::{HashMap, HashSet},
    io::Cursor,
    sync::LazyLock,
    time::Duration,
};
use tokio::{
    sync::Semaphore,
    task::JoinSet,
    time::{timeout_at, Instant},
};

const MAX_BATCH: usize = 40;
const USERS: &str = "https://users.roblox.com/v1";
const UNAVAILABLE: &str = "Roblox profile information is unavailable. Try again later.";
const UNKNOWN: &str = "Roblox couldn’t find that account. Enter its username or user ID.";
const INVALID: &str = "Enter a Roblox username or a positive numeric user ID.";

static HTTP: LazyLock<Option<Client>> = LazyLock::new(|| {
    Client::builder()
        .https_only(true)
        .redirect(reqwest::redirect::Policy::none())
        .connect_timeout(Duration::from_secs(3))
        .timeout(Duration::from_secs(5))
        .user_agent("Elixir Desktop")
        .build()
        .ok()
});

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct User {
    id: String,
    name: String,
    display_name: String,
    verified: bool,
}

#[derive(Serialize)]
pub struct Profile {
    #[serde(flatten)]
    user: User,
    count: Option<u64>,
    followers: Option<u64>,
    following: Option<u64>,
    description: String,
    created: String,
}

#[derive(Serialize)]
pub struct Avatar {
    id: String,
    image: String,
}

#[derive(Serialize)]
struct WornItem {
    id: String,
    name: String,
    kind: String,
}

#[derive(Serialize)]
pub struct Appearance {
    image: Option<String>,
    items: Vec<WornItem>,
}

#[derive(Serialize)]
pub struct Community {
    id: String,
    name: String,
    role: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    description: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    members: Option<u64>,
}

fn numeric_id(name: &str) -> Option<u64> {
    if name.is_empty()
        || name.len() > 19
        || name.starts_with('0')
        || !name.bytes().all(|b| b.is_ascii_digit())
    {
        return None;
    }
    name.parse::<u64>().ok().filter(|&n| n <= i64::MAX as u64)
}

fn batch(ids: &[String]) -> Vec<u64> {
    let mut seen = HashSet::new();
    ids.iter()
        .take(MAX_BATCH)
        .filter_map(|id| numeric_id(id))
        .filter(|id| seen.insert(*id))
        .collect()
}

async fn fetch(request: RequestBuilder, limit: usize) -> Result<Vec<u8>, String> {
    let mut response = request.send().await.map_err(|_| UNAVAILABLE)?;
    match response.status().as_u16() {
        200 => {}
        404 => return Err(UNKNOWN.into()),
        401 | 403 => return Err("Roblox has restricted access to this profile.".into()),
        429 => return Err("Roblox is limiting requests. Wait a moment and try again.".into()),
        _ => return Err(UNAVAILABLE.into()),
    }
    if response.content_length().unwrap_or(0) > limit as u64 {
        return Err(UNAVAILABLE.into());
    }
    let mut data = Vec::new();
    while let Some(chunk) = response.chunk().await.map_err(|_| UNAVAILABLE)? {
        if chunk.len() > limit - data.len() {
            return Err(UNAVAILABLE.into());
        }
        data.extend_from_slice(&chunk);
    }
    Ok(data)
}

async fn metadata(request: RequestBuilder) -> Result<Value, String> {
    serde_json::from_slice(&fetch(request, 256 * 1024).await?).map_err(|_| UNAVAILABLE.into())
}

fn parse_user(data: &Value) -> Option<User> {
    if data["isBanned"] == true {
        return None;
    }
    let id = data["id"]
        .as_u64()
        .filter(|&n| n > 0 && n <= i64::MAX as u64)?;
    let name = data["name"]
        .as_str()
        .filter(|s| !s.is_empty() && s.len() <= 64)?;
    let display = data["displayName"]
        .as_str()
        .filter(|s| !s.is_empty() && s.len() <= 256)
        .unwrap_or(name);
    Some(User {
        id: id.to_string(),
        name: name.into(),
        display_name: display.into(),
        verified: data["hasVerifiedBadge"] == true,
    })
}

async fn resolve(client: &Client, input: &str) -> Result<u64, String> {
    let input = input.trim();
    if input.bytes().all(|b| b.is_ascii_digit()) {
        return numeric_id(input).ok_or_else(|| INVALID.into());
    }
    let name = input.strip_prefix('@').unwrap_or(input);
    if name.is_empty()
        || name.len() > 20
        || !name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b' ')
    {
        return Err(INVALID.into());
    }
    let response = metadata(
        client
            .post(format!("{USERS}/usernames/users"))
            .json(&json!({"usernames": [name], "excludeBannedUsers": true})),
    )
    .await?;
    let row = &response["data"][0];
    row["id"]
        .as_u64()
        .filter(|&n| n > 0 && n <= i64::MAX as u64)
        .ok_or_else(|| UNKNOWN.into())
}

async fn count(client: &Client, id: u64, kind: &str) -> Option<u64> {
    let url = format!("https://friends.roblox.com/v1/users/{id}/{kind}/count");
    metadata(client.get(url)).await.ok()?["count"].as_u64()
}

#[tauri::command]
pub async fn friends(user: String) -> Result<Profile, String> {
    let client = HTTP.as_ref().ok_or(UNAVAILABLE)?;
    let id = resolve(client, &user).await?;
    let (data, count, followers, following) = tokio::join!(
        metadata(client.get(format!("{USERS}/users/{id}"))),
        count(client, id, "friends"),
        count(client, id, "followers"),
        count(client, id, "followings")
    );
    let data = data?;
    let user = parse_user(&data)
        .filter(|user| user.id == id.to_string())
        .ok_or(UNKNOWN)?;
    Ok(Profile {
        user,
        count,
        followers,
        following,
        description: data["description"]
            .as_str()
            .unwrap_or_default()
            .chars()
            .take(1500)
            .collect(),
        created: data["created"]
            .as_str()
            .and_then(|s| s.get(..10))
            .unwrap_or_default()
            .to_owned(),
    })
}

#[tauri::command]
pub async fn profiles(ids: Vec<String>) -> Result<Vec<User>, String> {
    let ids = batch(&ids);
    if ids.is_empty() {
        return Ok(Vec::new());
    }
    let client = HTTP.as_ref().ok_or(UNAVAILABLE)?;
    let response = metadata(
        client
            .post(format!("{USERS}/users"))
            .json(&json!({"userIds":ids, "excludeBannedUsers":true})),
    )
    .await?;
    let mut rows: HashMap<_, _> = response["data"]
        .as_array()
        .ok_or(UNAVAILABLE)?
        .iter()
        .filter_map(parse_user)
        .map(|row| (row.id.clone(), row))
        .collect();
    Ok(ids
        .iter()
        .filter_map(|id| rows.remove(&id.to_string()))
        .collect())
}

fn object_id(row: &Value) -> Option<String> {
    row["id"]
        .as_u64()
        .filter(|&id| id > 0 && id <= i64::MAX as u64)
        .map(|id| id.to_string())
}

fn worn_items(data: &Value) -> Result<Vec<WornItem>, String> {
    let assets = data["avatarModel"]["assets"]
        .as_array()
        .ok_or(UNAVAILABLE)?;
    Ok(assets
        .iter()
        .filter_map(|asset| {
            Some(WornItem {
                id: object_id(asset)?,
                name: asset["name"].as_str()?.chars().take(160).collect(),
                kind: asset["assetType"]["name"]
                    .as_str()
                    .unwrap_or_default()
                    .chars()
                    .take(64)
                    .collect(),
            })
        })
        .collect())
}

#[tauri::command]
pub async fn avatar(user: String) -> Result<Appearance, String> {
    let client = HTTP.as_ref().ok_or(UNAVAILABLE)?;
    let id = resolve(client, &user).await?;
    let url = format!("https://avatar.roblox.com/v4/avatar/users/{id}?selectionTypes=AvatarModel");
    let (data, images) = tokio::join!(metadata(client.get(url)), pictures(vec![id], BODY));
    Ok(Appearance {
        image: images.into_iter().next().map(|item| item.image),
        items: worn_items(&data?)?,
    })
}

fn membership(row: &Value) -> Option<Community> {
    let group = &row["group"];
    Some(Community {
        id: object_id(group)?,
        name: group["name"].as_str()?.chars().take(160).collect(),
        role: row["role"]["name"]
            .as_str()
            .unwrap_or_default()
            .chars()
            .take(120)
            .collect(),
        description: group["description"]
            .as_str()
            .filter(|s| !s.is_empty())
            .map(|s| s.chars().take(512).collect()),
        members: group["memberCount"].as_u64(),
    })
}

#[tauri::command]
pub async fn communities(user: String) -> Result<Vec<Community>, String> {
    let client = HTTP.as_ref().ok_or(UNAVAILABLE)?;
    let id = resolve(client, &user).await?;
    let url = format!("https://groups.roblox.com/v2/users/{id}/groups/roles");
    let data = metadata(client.get(url)).await?;
    let mut seen = HashSet::new();
    Ok(data["data"]
        .as_array()
        .ok_or(UNAVAILABLE)?
        .iter()
        .filter_map(membership)
        .filter(|row| seen.insert(row.id.clone()))
        .collect())
}

#[derive(Clone, Copy)]
struct Picture {
    endpoint: &'static str,
    suffix: &'static str,
    size: u32,
}

const HEAD: Picture = Picture {
    endpoint: "users/avatar-headshot?userIds",
    suffix: "/150/150/AvatarHeadshot/Png/noFilter",
    size: 150,
};
const BODY: Picture = Picture {
    endpoint: "users/avatar?userIds",
    suffix: "/420/420/Avatar/Png/noFilter",
    size: 420,
};
const GROUP: Picture = Picture {
    endpoint: "groups/icons?groupIds",
    suffix: "/150/150/Image/Png/noFilter",
    size: 150,
};

fn thumbnail(item: &Value, kind: Picture) -> Option<Url> {
    if item["state"] != "Completed" {
        return None;
    }
    let url = Url::parse(item["imageUrl"].as_str()?).ok()?;
    (url.scheme() == "https"
        && url.host_str() == Some("tr.rbxcdn.com")
        && url.username().is_empty()
        && url.password().is_none()
        && url.port().is_none()
        && url.path().ends_with(kind.suffix))
    .then_some(url)
}

fn png(data: Vec<u8>, size: u32) -> Option<String> {
    let mut reader = ImageReader::with_format(Cursor::new(data), ImageFormat::Png);
    let mut limits = Limits::default();
    limits.max_image_width = Some(size);
    limits.max_image_height = Some(size);
    limits.max_alloc = Some(4 * 1024 * 1024);
    reader.limits(limits);
    let image = reader.decode().ok()?;
    if image.width() != size || image.height() != size {
        return None;
    }
    let mut out = Cursor::new(Vec::new());
    image.write_to(&mut out, ImageFormat::Png).ok()?;
    Some(format!(
        "data:image/png;base64,{}",
        STANDARD.encode(out.into_inner())
    ))
}

#[tauri::command]
pub async fn avatars(ids: Vec<String>) -> Vec<Avatar> {
    pictures(batch(&ids), HEAD).await
}

#[tauri::command]
pub async fn community_images(ids: Vec<String>) -> Vec<Avatar> {
    pictures(batch(&ids[..ids.len().min(20)]), GROUP).await
}

async fn pictures(ids: Vec<u64>, kind: Picture) -> Vec<Avatar> {
    static SLOTS: Semaphore = Semaphore::const_new(6);
    let Some(client) = HTTP.as_ref() else {
        return Vec::new();
    };
    if ids.is_empty() {
        return Vec::new();
    }
    let joined = ids.iter().map(u64::to_string).collect::<Vec<_>>().join(",");
    let size = kind.size;
    let url = format!("https://thumbnails.roblox.com/v1/{}={joined}&size={size}x{size}&format=Png&isCircular=false", kind.endpoint);
    let Ok(data) = metadata(client.get(url)).await else {
        return Vec::new();
    };
    let Some(items) = data["data"].as_array() else {
        return Vec::new();
    };
    let mut jobs = JoinSet::new();
    let mut seen = HashSet::new();
    for item in items {
        let (Some(id), Some(url)) = (item["targetId"].as_u64(), thumbnail(item, kind)) else {
            continue;
        };
        if !ids.contains(&id) || !seen.insert(id) {
            continue;
        }
        jobs.spawn(async move {
            let _slot = SLOTS.acquire().await.ok()?;
            let limit = if size == 420 { 1024 * 1024 } else { 256 * 1024 };
            let image = png(fetch(client.get(url), limit).await.ok()?, size)?;
            Some((
                id,
                Avatar {
                    id: id.to_string(),
                    image,
                },
            ))
        });
    }
    let deadline = Instant::now() + Duration::from_secs(7);
    let mut results = HashMap::new();
    while let Ok(Some(job)) = timeout_at(deadline, jobs.join_next()).await {
        if let Ok(Some((id, avatar))) = job {
            results.insert(id, avatar);
        }
    }
    ids.into_iter()
        .filter_map(|id| results.remove(&id))
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ids_keep_precision_and_ignore_bad_or_repeated_keys() {
        let ids = [
            "2",
            "1",
            "2",
            "0",
            "-1",
            "01",
            "3#",
            "9223372036854775808",
            "9007199254740993",
        ]
        .map(String::from);
        assert_eq!(batch(&ids), [2, 1, 9007199254740993]);
        let data = json!({"id":9007199254740993_u64,"name":"Example","hasVerifiedBadge":true});
        let user = serde_json::to_value(parse_user(&data).unwrap()).unwrap();
        assert_eq!(user["id"], "9007199254740993");
        assert_eq!(user["displayName"], "Example");
        assert_eq!(user["verified"], true);
        assert!(parse_user(&json!({"id":1,"name":"Example","isBanned":true})).is_none());
    }

    #[test]
    fn accepts_only_completed_roblox_headshots() {
        let url = "https://tr.rbxcdn.com/abc/150/150/AvatarHeadshot/Png/noFilter";
        let row = |link: &str| json!({"state":"Completed","imageUrl":link});
        assert!(thumbnail(&row(url), HEAD).is_some());
        assert!(thumbnail(&row(&url.replace("https:", "http:")), HEAD).is_none());
        assert!(thumbnail(&row(&url.replace("tr.rbxcdn.com", "example.com")), HEAD).is_none());
        assert!(thumbnail(&row(&url.replace("AvatarHeadshot", "Game")), HEAD).is_none());
        assert!(thumbnail(&json!({"state":"Pending","imageUrl":url}), HEAD).is_none());
        assert!(thumbnail(&row(url), BODY).is_none());
        assert!(thumbnail(&row(url), GROUP).is_none());
        assert!(thumbnail(
            &row("https://tr.rbxcdn.com/abc/420/420/Avatar/Png/noFilter"),
            BODY
        )
        .is_some());
        assert!(thumbnail(
            &row("https://tr.rbxcdn.com/abc/150/150/Image/Png/noFilter"),
            GROUP
        )
        .is_some());
        assert!(png(b"<svg/>".to_vec(), 150).is_none());
    }

    #[test]
    fn extracts_current_avatar_assets_and_public_memberships() {
        let model = json!({"avatarModel":{"assets":[
            {"id":9007199254740993_u64, "name":"Example cap", "assetType":{"name":"Hat"}},
            {"id":0,"name":"Invalid"}
        ]}});
        let items = worn_items(&model).unwrap();
        assert_eq!(items.len(), 1);
        assert_eq!(items[0].id, "9007199254740993");
        assert_eq!(items[0].kind, "Hat");
        assert!(worn_items(&json!({})).is_err());
        let public = membership(&json!({"group":{"id":17,"name":"Chess","memberCount":100},
                                        "role":{"name":"Member"}}))
        .unwrap();
        assert_eq!(public.id, "17");
        assert_eq!(public.role, "Member");
        assert_eq!(public.members, Some(100));
        assert!(public.description.is_none());
        assert!(membership(&json!({"group":null})).is_none());
    }
}
