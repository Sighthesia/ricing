// Bridge YesPlayMusic's read-only player/lyrics snapshots into the local
// channel watched by Afloat's lyric helper. Newline-delimited JSON, one object
// per update, as described in YesPlayMusic's plugin guide (3.1.0+).

const CHANNEL = "afloat-lyrics";
const encoder = new TextEncoder();

let connection = null;
let connecting = null;
let writeChain = Promise.resolve();
let announced = false;
let lastLyricsKey = "";

function closeConnection() {
    const conn = connection;
    connection = null;
    if (!conn)
        return;
    try {
        conn.close();
    } catch (_) {
        // The channel may already be gone; the next update reconnects.
    }
}

function getConnection() {
    if (connection)
        return Promise.resolve(connection);
    if (!connecting) {
        connecting = host.ipc.connect(CHANNEL).then(conn => {
            connection = conn;
            if (!announced) {
                announced = true;
                console.info("[afloat.lyrics] connected to", CHANNEL);
            }
            return conn;
        });
        connecting.catch(() => {}).finally(() => {
            connecting = null;
        });
    }
    return connecting;
}

function send(type, payload) {
    const body = payload && typeof payload === "object" ? payload : {};
    const line = JSON.stringify(Object.assign({ type: type }, body)) + "\n";
    // host.ipc writes complete one at a time; serialise our own callers too.
    writeChain = writeChain.then(async () => {
        const conn = await getConnection();
        await conn.write(encoder.encode(line));
    }).catch(() => {
        closeConnection();
    });
    return writeChain;
}

function stableKey(value) {
    try {
        return JSON.stringify(value === undefined ? null : value);
    } catch (_) {
        return String(value);
    }
}

async function pushLyrics(snapshot) {
    if (!snapshot || typeof snapshot !== "object")
        return;

    const key = stableKey({
        track: snapshot.track || null,
        loading: !!snapshot.loading,
        lyrics: snapshot.lyrics || null
    });
    if (key === lastLyricsKey)
        return;
    lastLyricsKey = key;
    await send("lyrics", snapshot);
}

async function pushState() {
    try {
        // The playback event itself is low-frequency and has no updatedAt;
        // the read-only snapshot carries the full, coherent state.
        const snapshot = await host.player.current();
        await send("state", snapshot);
    } catch (error) {
        closeConnection();
    }
}

// Initial snapshots. host.player.lyrics() does not wait for an in-flight
// fetch, so a `loading` snapshot is expected and lyricsChanged will follow.
setTimeout(async () => {
    try {
        await pushLyrics(await host.player.lyrics());
    } catch (_) {
        // No lyric permission yet, or nothing playing; the event will retry.
    }
    await pushState();
}, 0);

// A paused session stops emitting payloads. Keep the bridge's freshness
// window alive without turning this into a high-frequency position stream.
setInterval(() => {
    void pushState();
}, 5000);

export async function lyricsChanged(snapshot) {
    await pushLyrics(snapshot);
}

export async function playback() {
    await pushState();
}
