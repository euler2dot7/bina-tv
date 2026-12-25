# type into the web page on the TV through the phone remote
until journalctl -u bina-www | grep -q "ad%20script"; do sleep 1; done; sleep 2
curl -sS -H "Content-Type: application/json" -d '{"do":"text","text":"Hello Pi_3?"}' http://localhost/api/do
