import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.prefs.AbstractPreferences;
import java.util.prefs.Preferences;
import java.util.prefs.PreferencesFactory;

/** In-memory preferences only: no Windows registry or home-directory persistence. */
public final class WorkspacePreferencesFactory implements PreferencesFactory {
    private final Preferences user = new MemoryNode(null, "");
    private final Preferences system = new MemoryNode(null, "");
    public Preferences userRoot() { return user; }
    public Preferences systemRoot() { return system; }

    private static final class MemoryNode extends AbstractPreferences {
        private final Map<String, String> values = new ConcurrentHashMap<>();
        private final Map<String, MemoryNode> children = new ConcurrentHashMap<>();
        MemoryNode(AbstractPreferences parent, String name) { super(parent, name); }
        protected void putSpi(String key, String value) { values.put(key, value); }
        protected String getSpi(String key) { return values.get(key); }
        protected void removeSpi(String key) { values.remove(key); }
        protected void removeNodeSpi() { values.clear(); children.clear(); }
        protected String[] keysSpi() { return values.keySet().toArray(new String[0]); }
        protected String[] childrenNamesSpi() { return children.keySet().toArray(new String[0]); }
        protected AbstractPreferences childSpi(String name) {
            return children.computeIfAbsent(name, key -> new MemoryNode(this, key));
        }
        protected void syncSpi() { }
        protected void flushSpi() { }
    }
}
