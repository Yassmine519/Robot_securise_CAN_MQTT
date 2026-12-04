# IDS — détection d'intrusion par IA

- `features.py` : 29 mesures par fenêtre d'1 s.
- `entrainer_ids.py` : entraînement (règles + Isolation Forest).
- `ids_temps_reel.py` : IDS en direct, page web (http://localhost:8090), verdict sur `robot/r1/ids`.
- `modele/` : modèle entraîné. `donnees/` : jeu de données étiqueté.
- `rapport_entrainement.md` : résultats détaillés.

```bash
python -m venv .venv && . .venv/Scripts/activate
pip install scikit-learn paho-mqtt numpy
python ids_temps_reel.py
```
