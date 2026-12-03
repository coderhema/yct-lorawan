const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>YABATECH LoRa Box</title>
<style>
*{box-sizing:border-box;font-family:system-ui,sans-serif;margin:0;padding:0}
body{background:#f5f5f5;min-height:100vh;padding:1rem}
header{display:flex;justify-content:space-between;align-items:center;margin-bottom:1rem;padding:1rem;background:#fff;border-radius:8px;box-shadow:0 2px 4px rgba(0,0,0,.1)}
h1{font-size:1.25rem;color:#1a1a2e}
#statusBtn{background:#1a1a2e;color:#fff;border:none;padding:.5rem 1rem;border-radius:4px;cursor:pointer}
#statusBtn:hover{background:#16213e}
.card{background:#fff;border-radius:8px;padding:1rem;margin-bottom:1rem;box-shadow:0 2px 4px rgba(0,0,0,.1)}
h2{font-size:1rem;color:#1a1a2e;margin-bottom:.75rem;border-bottom:1px solid #eee;padding-bottom:.5rem}
.room{display:flex;flex-wrap:wrap;gap:.5rem;margin-bottom:.5rem;padding:.5rem;background:#fafafa;border-radius:4px}
.room h3{width:100%;font-size:.9rem;color:#1a1a2e;margin-bottom:.25rem}
.btn{flex:1 0 80px;padding:.5rem;border:none;border-radius:4px;cursor:pointer;font-size:.8rem;transition:.2s}
.btn.seen{background:#28a745;color:#fff}
.btn.understood{background:#17a2b8;color:#fff}
.btn.question{background:#ffc107;color:#1a1a2e}
.btn.repeat{background:#dc3545;color:#fff}
.btn:disabled{opacity:.6;cursor:not-allowed}
.reply{width:100%;margin-top:.5rem;padding:.5rem;border:1px solid #ddd;border-radius:4px;font-size:.8rem;min-height:60px}
.stats{display:grid;grid-template-columns:repeat(auto-fit,minmax(120px,1fr));gap:.5rem;font-size:.8rem}
.stat{background:#f8f9fa;padding:.5rem;border-radius:4px;text-align:center}
.stat-label{display:block;color:#6c757d;margin-bottom:.25rem}
.stat-value{font-weight:600;color:#1a1a2e}
#setupModal{position:fixed;top:0;left:0;width:100%;height:100%;background:rgba(0,0,0,.5);display:none;align-items:center;justify-content:center;z-index:100}
#setupModal.show{display:flex}
.modal-content{background:#fff;padding:1.5rem;border-radius:8px;width:100%;max-width:400px}
.modal-content h2{margin-top:0}
.form-group{margin-bottom:1rem}
label{display:block;margin-bottom:.25rem;font-size:.9rem}
select,input{width:100%;padding:.5rem;border:1px solid #ddd;border-radius:4px;font-size:.9rem}
.modal-actions{display:flex;gap:.5rem;justify-content:flex-end}
.modal-actions button{padding:.5rem 1rem;border:none;border-radius:4px;cursor:pointer}
#cancelBtn{background:#6c757d;color:#fff}
#saveBtn{background:#1a1a2e;color:#fff}
.hidden{display:none}
</style>
</head>
<body>
<header>
<h1 id="title">YABATECH LoRa Box</h1>
<button id="statusBtn" onclick="openSetup()">Box Setup</button>
</header>

<div class="card">
<h2>Status</h2>
<div id="status">Loading...</div>
</div>

<div class="card">
<h2>Rooms</h2>
<div id="rooms">Loading...</div>
</div>

<div id="setupModal">
<div class="modal-content">
<h2>Box Setup</h2>
<div class="form-group">
<label>Setup PIN</label>
<input type="password" id="pinInput" placeholder="Enter setup PIN">
</div>
<div class="form-group">
<label>Role</label>
<select id="roleSelect">
<option value="0">Lecturer Box</option>
</select>
</div>
<div class="modal-actions">
<button id="cancelBtn" onclick="closeSetup()">Cancel</button>
<button id="saveBtn" onclick="saveSetup()">Save</button>
</div>
</div>
</div>

<script>
let roomsData = {};
let currentRole = 0;
let currentRoom = 0;

async function fetchStatus() {
try {
const res = await fetch('/status');
const data = await res.json();
currentRole = data.role;
currentRoom = data.room;
document.getElementById('title').textContent = currentRole === 0 ? 'YABATECH LoRa Lecturer Box' : 'YABATECH LoRa Room ' + currentRoom;
roomsData = data.rooms;
render();
} catch (e) {
console.error(e);
document.getElementById('status').textContent = 'Error loading status';
}
}

function render() {
const statusDiv = document.getElementById('status');
statusDiv.innerHTML = '<div class="stats">' +
'<div class="stat"><span class="stat-label">Role</span><span class="stat-value">' + (currentRole === 0 ? 'Lecturer' : 'Room ' + currentRoom) + '</span></div>' +
'<div class="stat"><span class="stat-label">SSID</span><span class="stat-value">YABATECH_LoRa_' + (currentRole === 0 ? 'TX' : 'R' + currentRoom) + '</span></div>' +
'<div class="stat"><span class="stat-label">Rooms Configured</span><span class="stat-value">' + Object.keys(roomsData).length + '</span></div>' +
'</div>';

const roomsDiv = document.getElementById('rooms');
if (currentRole === 0) {
let html = '';
for (const [num, room] of Object.entries(roomsData)) {
const lastHeard = room.lastHeard ? '<span style="color:#28a745">Active ' + Math.floor((Date.now() - room.lastHeard) / 1000) + 's ago</span>' : '<span style="color:#dc3545">No signal</span>';
html += '<div class="room">' +
'<h3>Room ' + num + ' ' + lastHeard + '</h3>' +
'<div class="stat"><span class="stat-label">RSSI</span><span class="stat-value">' + room.rssi + ' dBm</span></div>' +
'<div class="stat"><span class="stat-label">SNR</span><span class="stat-value">' + room.snr.toFixed(1) + ' dB</span></div>' +
'<div class="stat"><span class="stat-label">Seen</span><span class="stat-value">' + room.reactions[0] + '</span></div>' +
'<div class="stat"><span class="stat-label">Understood</span><span class="stat-value">' + room.reactions[1] + '</span></div>' +
'<div class="stat"><span class="stat-label">Question</span><span class="stat-value">' + room.reactions[2] + '</span></div>' +
'<div class="stat"><span class="stat-label">Repeat</span><span class="stat-value">' + room.reactions[3] + '</span></div>' +
(room.reply ? '<div style="width:100%;margin-top:.5rem;padding:.5rem;background:#fff3cd;border-radius:4px;font-size:.8rem">Reply: ' + room.reply + '</div>' : '') +
'</div>';
}
roomsDiv.innerHTML = html || '<p>No room data yet</p>';
} else {
const room = roomsData[currentRoom];
if (room) {
let html = '<div class="room">' +
'<h3>Room ' + currentRoom + ' Reactions</h3>' +
'<button class="btn seen" onclick="sendReaction(0)" ' + (room.reactions[0] > 0 ? '' : 'disabled') + '>Seen (' + room.reactions[0] + ')</button>' +
'<button class="btn understood" onclick="sendReaction(1)" ' + (room.reactions[1] > 0 ? '' : 'disabled') + '>Understood (' + room.reactions[1] + ')</button>' +
'<button class="btn question" onclick="sendReaction(2)" ' + (room.reactions[2] > 0 ? '' : 'disabled') + '>Question (' + room.reactions[2] + ')</button>' +
'<button class="btn repeat" onclick="sendReaction(3)" ' + (room.reactions[3] > 0 ? '' : 'disabled') + '>Repeat (' + room.reactions[3] + ')</button>' +
'<textarea class="reply" placeholder="Type reply (max 60 chars)..." maxlength="60" id="replyInput"></textarea>' +
'<button class="btn" style="width:100%;background:#1a1a2e;color:#fff;margin-top:.5rem" onclick="sendReply()">Send Reply</button>' +
'</div>';
roomsDiv.innerHTML = html;
} else {
roomsDiv.innerHTML = '<p>No data for this room</p>';
}
}
}

async function sendReaction(type) {
try {
await fetch('/react', {
method: 'POST',
headers: {'Content-Type': 'application/json'},
body: JSON.stringify({room: currentRoom, type: type})
});
fetchStatus();
} catch (e) { console.error(e); }
}

async function sendReply() {
const reply = document.getElementById('replyInput').value;
if (!reply) return;
try {
await fetch('/reply', {
method: 'POST',
headers: {'Content-Type': 'application/json'},
body: JSON.stringify({room: currentRoom, reply: reply})
});
document.getElementById('replyInput').value = '';
fetchStatus();
} catch (e) { console.error(e); }
}

function openSetup() {
document.getElementById('setupModal').classList.add('show');
document.getElementById('pinInput').value = '';
const roleSelect = document.getElementById('roleSelect');
roleSelect.innerHTML = '<option value="0">Lecturer Box</option>';
for (let i = 1; i <= 6; i++) {
roleSelect.innerHTML += '<option value="' + i + '">Room ' + i + '</option>';
}
roleSelect.value = currentRole === 0 ? 0 : currentRoom;
}

function closeSetup() {
document.getElementById('setupModal').classList.remove('show');
}

async function saveSetup() {
const pin = document.getElementById('pinInput').value;
const role = parseInt(document.getElementById('roleSelect').value);
try {
const res = await fetch('/setup', {
method: 'POST',
headers: {'Content-Type': 'application/x-www-form-urlencoded'},
body: 'pin=' + encodeURIComponent(pin) + '&role=' + role
});
if (res.ok) {
closeSetup();
setTimeout(() => { window.location.reload(); }, 1000);
} else {
alert('Invalid PIN or error');
}
} catch (e) { console.error(e); alert('Error saving'); }
}

setInterval(fetchStatus, 5000);
fetchStatus();
</script>
</body>
</html>
)rawliteral";