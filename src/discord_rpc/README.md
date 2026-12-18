# Elixir Discord RPC

The game client links a Rust static library that implements the Rich Presence subset of [Lachee's Discord RPC client](https://github.com/Lachee/discord-rpc-csharp/tree/933f22ff9b2417be04a7c71eca2de66ebd6d4ef7). Its MIT license is in [LICENSE](LICENSE).

## Runtime behavior

The primary Roblox window creates the client when the user enables sharing. The Rust worker waits for an experience before opening a Discord desktop pipe. It uses the [version 1 handshake and SET_ACTIVITY protocol](https://docs.discord.com/developers/topics/rpc), handles split frames and ping requests, and associates each reply with its request nonce. Readiness and activity acknowledgement are reported separately. Discord's [activity privacy controls](https://support.discord.com/hc/en-us/articles/7931156448919-Activity-Sharing-on-Discord-FAQ) determine who can see activity.

Elixir queues the current activity independently of Roblox metadata requests. After 750 ms it can send a basic activity while the name and icon are still loading. Newer updates replace pending ones. When the server rejects an update, the client tries a text-only version. If that also fails, it clears the previous activity and closes the connection before retrying. Missing acknowledgements time out after five seconds. The worker honors a five-update budget per twenty seconds and prioritizes clearing activity.

The C++ runtime owns the game observer and the client handle. It forwards only the display fields needed for presence. The Rust worker owns the pipe and joins before the handle is destroyed. The launcher receives fixed status codes.

## Tests

Configure the Windows build with `-DELIXIR_GRAPHICS_CHECKS=ON` and build `elixir_discord_presence_test`. Run the Discord tests with `ctest --test-dir build -R discord --output-on-failure` using your build directory. The tests use dedicated local pipe names, generated replies and synthetic game metadata. They can run with the Discord desktop app closed.
