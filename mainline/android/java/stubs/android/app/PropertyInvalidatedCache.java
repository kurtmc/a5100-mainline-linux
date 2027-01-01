package android.app;

public abstract class PropertyInvalidatedCache<Query, Result> {
	public PropertyInvalidatedCache(int most, String property, String name) {}
	public abstract Result recompute(Query q);
	public Result query(Query q) { return null; }
}
