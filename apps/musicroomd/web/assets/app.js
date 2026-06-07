const state = {
  roomId: "",
  joinToken: "",
  ownerToken: "",
  sessionId: "",
  ws: null,
  currentTrackId: "",
  owner: false
};

const el = id => document.getElementById(id);

function setStatus(text) {
  el("status").textContent = text;
}

async function api(path, options = {}) {
  const response = await fetch(path, {
    headers: { "Content-Type": "application/json" },
    ...options
  });
  const text = await response.text();
  let data = {};
  if (text) {
    data = JSON.parse(text);
  }
  if (!response.ok) {
    throw new Error(data.error || response.statusText);
  }
  return data;
}

function send(event, payload = {}) {
  if (!state.ws || state.ws.readyState !== WebSocket.OPEN) {
    setStatus("未连接");
    return;
  }
  state.ws.send(JSON.stringify({ event, ...payload }));
}

function mediaUrl(trackId) {
  return `/media/${encodeURIComponent(trackId)}`;
}

function renderRoom(room) {
  el("roomName").textContent = room.name || "音乐室";
  el("roomMeta").textContent = `${room.id} · v${room.version}`;
  el("playbackState").textContent = room.state;
  el("memberCount").textContent = `${room.members.length} 人`;

  const queue = el("queue");
  queue.innerHTML = "";
  for (const item of room.queue) {
    const li = document.createElement("li");
    li.innerHTML = `<div class="track-title">${item.title || item.track_id}</div>
      <div class="track-meta">by ${item.requested_by || "listener"} · ${item.votes} votes</div>`;
    queue.appendChild(li);
  }

  const members = el("members");
  members.innerHTML = "";
  for (const member of room.members) {
    const li = document.createElement("li");
    li.innerHTML = `<span>${member.name}</span>${member.owner ? '<span class="owner">owner</span>' : ""}`;
    members.appendChild(li);
  }

  const player = el("player");
  if (room.current_track_id && room.current_track_id !== state.currentTrackId) {
    state.currentTrackId = room.current_track_id;
    player.src = mediaUrl(room.current_track_id);
  }
  if (room.state === "playing" && room.started_at_ms > 0) {
    const target = Math.max(0, (room.server_time_ms - room.started_at_ms) / 1000);
    if (Math.abs(player.currentTime - target) > 1.5) {
      player.currentTime = target;
    }
    player.play().catch(() => {});
  } else if (room.state === "paused") {
    if (room.position_ms >= 0 && Math.abs(player.currentTime - room.position_ms / 1000) > 1.5) {
      player.currentTime = room.position_ms / 1000;
    }
    player.pause();
  }
}

function connect(roomId, token) {
  if (state.ws) {
    state.ws.close();
  }
  const protocol = location.protocol === "https:" ? "wss" : "ws";
  state.ws = new WebSocket(`${protocol}://${location.host}/ws/rooms/${encodeURIComponent(roomId)}?token=${encodeURIComponent(token)}`);
  state.ws.onopen = () => {
    setStatus("已连接");
    send("join", { name: el("nickname").value || "Listener" });
  };
  state.ws.onmessage = event => {
    const message = JSON.parse(event.data);
    if (message.room) {
      renderRoom(message.room);
    }
  };
  state.ws.onclose = () => setStatus("已断开");
}

async function refreshSources() {
  const data = await api("/api/sources");
  el("trackCount").textContent = `${data.track_count || 0} 首`;
}

async function search() {
  const q = encodeURIComponent(el("query").value || "");
  const data = await api(`/api/search?q=${q}`);
  const results = el("results");
  results.innerHTML = "";
  for (const track of data.tracks || []) {
    const li = document.createElement("li");
    const row = document.createElement("div");
    row.className = "track-row";
    const info = document.createElement("div");
    info.innerHTML = `<div class="track-title">${track.title}</div><div class="track-meta">${track.mime}</div>`;
    const button = document.createElement("button");
    button.type = "button";
    button.textContent = "点歌";
    button.addEventListener("click", () => send("enqueue", { track_id: track.id }));
    row.append(info, button);
    li.appendChild(row);
    results.appendChild(li);
  }
}

el("createRoom").addEventListener("click", async () => {
  const data = await api("/api/rooms", {
    method: "POST",
    body: JSON.stringify({ name: el("roomTitle").value || "Music Room" })
  });
  state.roomId = data.room_id;
  state.joinToken = data.join_token;
  state.ownerToken = data.owner_token;
  state.owner = true;
  el("joinRoomId").value = data.room_id;
  el("joinToken").value = data.owner_token;
  connect(data.room_id, data.owner_token);
});

el("joinRoom").addEventListener("click", () => {
  state.roomId = el("joinRoomId").value;
  state.joinToken = el("joinToken").value;
  state.owner = false;
  connect(state.roomId, state.joinToken);
});

el("addSource").addEventListener("click", async () => {
  const type = el("sourceType").value;
  const root = el("sourcePath").value;
  await api("/api/sources", {
    method: "POST",
    body: JSON.stringify({ type, name: root.split("/").pop() || type, root })
  });
  await refreshSources();
  await search();
});

el("searchBtn").addEventListener("click", search);
el("query").addEventListener("keydown", event => {
  if (event.key === "Enter") {
    search();
  }
});
el("playBtn").addEventListener("click", () => send("play"));
el("pauseBtn").addEventListener("click", () => send("pause"));
el("skipBtn").addEventListener("click", () => send("vote_skip"));
el("player").addEventListener("seeked", () => {
  if (state.owner) {
    send("seek", { position_ms: Math.round(el("player").currentTime * 1000) });
  }
});

refreshSources().catch(err => setStatus(err.message));
search().catch(() => {});
