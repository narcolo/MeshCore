# First-time setup on CardputerZero

This guide describes the `v1.19.0-gui0.2.1` review candidate. It is not a claim
that the candidate App Store package has been built or published. The English and Polish
labels below are the labels used by the current GUI.

## Before starting

Power off the M5 CardputerZero before installing the CAP LoRa-1262; the CAP is
not hot-swappable. Attach a suitable LoRa antenna before powering on. The Full
package starts the Companion service and enables it at boot. Its BLE and local
TCP interfaces use the same Companion identity and radio.

## Configure a new radio profile with the wizard

Open **Setup → Radio setup → Wizard**. In Polish, open **Ustawienia →
Ustawienia radia → Kreator**.

1. **1/4 · Node name** (*1/4 · Nazwa węzła*): enter the name shown to other
   mesh users. This changes the displayed node name, not the node identity or
   keys.
2. **2/4 · Radio profile** (*2/4 · Profil radiowy*): choose a preset that
   matches the local network. If no preset matches, choose **Customize**
   (*Dostosuj*) and edit frequency, bandwidth, spreading factor (SF), and
   coding rate (CR). All communicating nodes need compatible radio settings,
   and settings must comply with local radio regulations.
3. **3/4 · Path hash length** (*3/4 · Długość skrótu*): choose 1, 2, or 3
   bytes. A preset can suggest the value.
4. **4/4 · Flood scope** (*4/4 · Zakres Flood*): choose **Discover from
   repeaters** (*Szukaj w przemiennikach*), **Enter manually** (*Wpisz
   ręcznie*), or **No scope** (*Bez zakresu*). Discovery tries reachable
   repeaters and displays the first usable scope list. It does not save
   discovered repeaters as contacts. Ask the local network operator which
   Flood scope to use; choose No scope when the network does not use one.
5. On **Review and apply** (*Przegląd i zastosuj*), review the node name, radio
   parameters, path hash, and Flood scope. Choose **Apply** (*Zastosuj
   zmiany*) to save. Leaving before Apply keeps the existing settings.

The wizard changes only settings that differ and reads them back from
Companion. It reports when a command fails or a read-back does not match.

## Adjust one radio parameter on an existing installation

Open **Setup → Radio setup → Manual setup** (*Ustawienia → Ustawienia radia →
Ręczna konfiguracja*). This opens the current radio settings without starting
the wizard. Select **Frequency** (*Częstotliwość*), **Bandwidth** (*Pasmo*),
**SF**, or **CR** with F/X or the arrow keys.

- Enter on Frequency opens a text field in MHz; enter the value and press
  Enter to save it into the draft.
- Enter on Bandwidth, SF, or CR opens the supported-value list. Select the
  value and press Enter.
- Tab finishes editing and opens the confirmation. Choose **Apply changes**
  (*Zastosuj zmiany*) to write and verify the profile, or Cancel to discard it.
  Other radio parameters remain at their current values.

To adjust only routing-related radio settings, use **Setup → Radio setup →
Network (path, scope)** (*Ustawienia → Ustawienia radia → Sieć (trasa,
zakres)*). It edits path-hash length and Flood scope without changing the radio
profile or node name.

## GPS and location tools

The saved GPS receiver preference is **Setup → GPS receiver** (*Ustawienia →
Odbiornik GPS*); it is Off on a fresh install. **Tools → GPS → GNSS Status**
(*Narzędzia → GPS → Status GNSS*) shows receiver state, satellites used,
coordinates, and fix age.

**Tools → GPS → Share my position** (*Narzędzia → GPS → Udostępnij moją
pozycję*) lets you choose a channel or Chat contact, then confirm one position
message. Flood Advert and Zero-hop Advert also offer Without coordinates or
With coordinates for that Advert only. These actions require explicit
confirmation. If GPS was Off, the GUI requests a temporary fix and restores
the saved Off preference when the action ends. GPS data is not added to normal
messages or Adverts automatically.

## Companion controls

Open **Setup → Companion** (*Ustawienia → Companion*). The first row toggles
**Start now** / **Stop now** (*Uruchom teraz* / *Zatrzymaj teraz*). The second
row, **Start on boot** (*Uruchamiaj przy starcie*), controls the service's
boot-start setting; it starts Companion, not the GUI. Companion continues
running when MeshCore's GUI is closed.
