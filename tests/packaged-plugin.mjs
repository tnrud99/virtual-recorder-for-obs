// Stands in for web/obs-player.html: same address, same messages.
const url = new URL(process.argv[2]);
const token = url.searchParams.get('token');
const videoId = url.searchParams.get('v');
const ws = new WebSocket('ws://localhost:' + url.searchParams.get('wsPort'));
let recording = null;

const send = (event, data) => ws.send(JSON.stringify({
    event, token, player_version: url.searchParams.get('playerVersion'),
    producer_id: 'test-player',
    ...(recording === null ? {} : { recording_id: recording }), ...data }));
const point = (sync_event, reaction_time, youtube_time) => send('timestamp', {
    videoId, reaction_time, youtube_time, relative_youtube_time: youtube_time,
    sync_event, youtube_first_play_time: youtube_time === null ? null : 1.234 });

ws.onopen = () => {
    send('connected', { videoId });
    send('player_ready', { videoId, title: '테스트 "영상"', duration: 212.5 });
};
ws.onmessage = ({ data }) => {
    const command = JSON.parse(data);
    if (command.action === 'startRecording') {
        recording = command.recording_id;
        point('start', 0, null);
        point('youtube_play', 1.234, 0.5);
        point('youtube_pause', 3.5, 2.766);
        point('youtube_play', 61.75, 100.125);
    } else if (command.action === 'stopRecording') {
        point('youtube_pause', 1800.001, 1838.376);
        point('end', 1800.002, 1838.376);
        send('recording_stopped', { videoId, count: 6 });
    }
};
ws.onerror = () => process.exit(1);
setTimeout(() => process.exit(2), 30000);
