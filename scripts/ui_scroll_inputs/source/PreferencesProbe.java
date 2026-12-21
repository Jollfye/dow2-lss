import java.util.prefs.Preferences;
public final class PreferencesProbe {
    public static void main(String[] args) {
        String actual = Preferences.userRoot().getClass().getName();
        if (!actual.equals("WorkspacePreferencesFactory$MemoryNode")) {
            throw new IllegalStateException("Unexpected preferences backend: " + actual);
        }
        System.out.println("MEMORY_PREFERENCES_CONFIRMED " + actual);
    }
}
